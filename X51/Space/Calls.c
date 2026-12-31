// The functions of OpenGL ES 3.0 for programs. What they change and draw with is the same as for web pages (../Web/Gl.c,
// GlDraw.c and GlCard.c); here are the names programs know things by, and what they ask.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Space.h"
#include "Core.h"
#include "Desktop.h"
#include "GLES3/gl31.h"

#define KINDS (ThingTransform + 1)
typedef struct { Thing **things; GLuint count, room; } Names;       // from 1 on
struct Core { Gl *gl; Desktop *desktop; Node node; Image image; Names names[KINDS]; GlTexture *usual[4]; uint32_t *shown; };    // the canvas is only its size and its pixels. usual: the textures without a name. shown: the pixels of the surface, which have their alpha first in memory, whatever the processor
static Core *core;                  // the one in use

#define SELF(nothing) Gl *gl = core ? core->gl : NULL; if (!gl) return nothing
#define FAIL(problem) do { glFail(gl, problem); return; } while (0)
#define ANY_LENGTH ((size_t)1 << 30)      // of what a program points at: nobody says how long it is

// MARK: - The space

int sizeCore(Core *own, int width, int height, uint32_t *pixels) {
    uint32_t *here = malloc((size_t)width * (size_t)height * 4);
    free(own->image.bitmap.pixels);
    own->image.bitmap = (Bitmap){ .width = width, .height = height, .columns = width, .rows = height, .pixels = here };
    own->shown = pixels;
    sizeGl(own->gl);
    int isRight = here && own->gl->color.data && (!(own->gl->hasDepth || own->gl->hasStencil) || own->gl->depth.data);
    own->gl->error = 0;
    return isRight;
}

// Where no texture is bound is one without a name.
static void fillUnits(Core *own) {
    for (int unit = 0; unit < UNITS; unit++) {
        if (!own->gl->units[unit].flat) own->gl->units[unit].flat = own->usual[0];
        if (!own->gl->units[unit].cube) own->gl->units[unit].cube = own->usual[1];
        if (!own->gl->units[unit].deep) own->gl->units[unit].deep = own->usual[2];
        if (!own->gl->units[unit].layers) own->gl->units[unit].layers = own->usual[3];
    }
}

Core *openCore(unsigned options, int width, int height, uint32_t *pixels) {
    static int isFound;
    if (!isFound) { isFound = 1; useFacet(); }
    Core *made = calloc(1, sizeof *made);
    if (!made) return NULL;
    made->node.image = &made->image;
    made->image.bitmap = (Bitmap){ .width = width, .height = height };
    Gl *gl = made->gl = makeGl(NULL, &made->node, 1);
    if (!gl) { free(made); return NULL; }
    gl->breaks = 0;                 // a program has to ask for that
    gl->isLatest = 1;
    gl->isDesktop = (options & SpaceDesktop) != 0;
    gl->packedKinds = GL_PACKED_S3TC | GL_PACKED_CURVED | GL_PACKED_RGTC;
    gl->hasDepth = (options & SpaceDepth) != 0;
    gl->hasStencil = (options & SpaceStencil) != 0;
    gl->isSmooth = (options & SpaceSmooth) != 0;
    gl->hasAlpha = (options & SpaceSeeThrough) != 0;
    gl->isKept = (options & SpaceKept) != 0;
    made->desktop = openDesktop(gl);
    if (!made->desktop || !sizeCore(made, width, height, pixels)) { closeCore(made); return NULL; }
    static const int targets[4] = { GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_3D, GL_TEXTURE_2D_ARRAY };
    for (int index = 0; index < 4; index++) { made->usual[index] = makeGlThing(gl, ThingTexture, 0); if (!made->usual[index]) { closeCore(made); return NULL; } made->usual[index]->target = targets[index]; }
    fillUnits(made);
    return made;
}

void useCore(Core *own) { core = own; useDesktop(own ? own->desktop : NULL); }
void showCore(Core *own) {
    const Bitmap *bitmap = &own->image.bitmap;
    size_t count = (size_t)bitmap->width * (size_t)bitmap->height;
    if (!own->gl->isChanged) return;        // it is there already
    facet.aim = (uint8_t *)own->shown;
    facet.aimBytes = count * 4;
    int isStraight = showStraight(own->gl);
    facet.aim = NULL;
    if (isStraight) { own->gl->isChanged = 0; own->gl->isShown = 1; return; }
    showGl(own->gl);
    for (size_t index = 0; index < count; index++) own->shown[index] = bigEndian(bitmap->pixels[index]);
}
void closeCore(Core *own) {
    if (core == own) core = NULL;
    closeDesktop(own->desktop);
    freeGl(own->gl);
    free(own->image.bitmap.pixels);
    for (int kind = 0; kind < KINDS; kind++) free(own->names[kind].things);
    free(own);
}

// MARK: - Names

// Each kind has names of its own, only shaders and programs have them together.
static Names *namesOf(enum ThingKind kind) { return &core->names[kind == ThingProgram ? ThingShader : kind]; }
static void *thingNamed(GLuint name, enum ThingKind kind) { const Names *names = namesOf(kind); return name && name < names->count && names->things[name] && names->things[name]->kind == kind ? names->things[name] : NULL; }
static GLuint nameOfThing(const void *thing) {
    const Names *names = thing ? namesOf(((const Thing *)thing)->kind) : NULL;
    for (GLuint name = 1; names && name < names->count; name++) if (names->things[name] == thing) return name;
    return 0;
}

#define NAMES_MOST (1u << 20)
static void *makeThing(GLuint name, enum ThingKind kind, int type) { // with that name, which nothing has; NULL: there is no memory
    Names *names = namesOf(kind);
    if (name >= names->room) {
        GLuint room = names->room ? names->room * 2 : 64;
        while (room <= name) room *= 2;
        Thing **grown = name < NAMES_MOST ? realloc(names->things, room * sizeof *grown) : NULL;
        if (!grown) { glFail(core->gl, GL_OUT_OF_MEMORY); return NULL; }
        memset(grown + names->room, 0, (room - names->room) * sizeof *grown);
        names->things = grown;
        names->room = room;
    }
    Thing *thing = makeGlThing(core->gl, kind, type);
    if (!thing) return NULL;
    names->things[name] = thing;
    if (name >= names->count) names->count = name + 1;
    return thing;
}
static GLuint makeNamed(enum ThingKind kind, int type) { GLuint name = namesOf(kind)->count ? namesOf(kind)->count : 1; return makeThing(name, kind, type) ? name : 0; }
static void makeSeveral(GLsizei count, GLuint *names, enum ThingKind kind) {
    SELF();
    if (count < 0) FAIL(GL_INVALID_VALUE);
    for (GLsizei index = 0; index < count; index++) names[index] = makeNamed(kind, 0);
}

static int isPartOf(const GlFramebuffer *framebuffer, const Thing *thing) {
    for (int index = 0; index < COLORS + 2; index++) {
        const Attachment *one = index < COLORS ? &framebuffer->colors[index] : index == COLORS ? &framebuffer->depth : &framebuffer->stencil;
        if ((const Thing *)one->texture == thing || (const Thing *)one->buffer == thing) return 1;
    }
    return 0;
}
static void takeOut(GlFramebuffer *framebuffer, const Thing *thing) {
    for (int index = 0; framebuffer && index < COLORS + 2; index++) {
        Attachment *one = index < COLORS ? &framebuffer->colors[index] : index == COLORS ? &framebuffer->depth : &framebuffer->stencil;
        if ((const Thing *)one->texture == thing || (const Thing *)one->buffer == thing) *one = (Attachment){ 0 };
    }
}
// Whether something that is not bound now still needs it. Then it only loses its name.
static int isNeeded(const Gl *gl, const Thing *thing) {
    if ((const Thing *)gl->program == thing) return 1;
    if (thing->kind == ThingProgram && isCaptured(gl, (const GlProgram *)thing)) return 1;
    for (const Thing *one = gl->things; one; one = one->next) {
        if (one->kind == ThingArrays && thing->kind == ThingBuffer && one != (const Thing *)gl->arrays) {
            const GlArrays *arrays = (const GlArrays *)one;
            if ((const Thing *)arrays->elements == thing) return 1;
            for (int index = 0; index < ATTRIBUTES; index++) if ((const Thing *)arrays->arrays[index].buffer == thing) return 1;
        }
        if (one->kind == ThingFramebuffer && one != (const Thing *)gl->drawn && one != (const Thing *)gl->read && isPartOf((const GlFramebuffer *)one, thing)) return 1;
        if (one->kind == ThingTransform && one != (const Thing *)gl->transform) for (int part = 0; part < CAPTURES; part++) if ((const Thing *)((const GlTransform *)one)->parts[part].buffer == thing) return 1;
        if (one->kind == ThingProgram) for (int side = 0; side < 2; side++) if ((const Thing *)((const GlProgram *)one)->attached[side] == thing) return 1;
    }
    return 0;
}
static void endNamed(GLuint name, enum ThingKind kind) {
    Gl *gl = core->gl;
    Thing *thing = thingNamed(name, kind);
    if (!thing) return;
    if (kind == ThingTransform && ((const GlTransform *)thing)->isActive) FAIL(GL_INVALID_OPERATION);
    if ((kind == ThingProgram || kind == ThingShader) && isNeeded(gl, thing)) { thing->isGone = 1; return; }      // these keep their names, too, until nobody needs them
    namesOf(kind)->things[name] = NULL;
    takeOut(gl->drawn, thing);
    takeOut(gl->read, thing);
    if (isNeeded(gl, thing)) { unbindGlThing(gl, thing); if (kind == ThingTexture) fillUnits(core); return; }
    endGlThing(gl, thing);
    if (kind == ThingTexture) fillUnits(core);
    if (kind == ThingShader) { free(((GlShader *)thing)->source); freeShader(((GlShader *)thing)->shader); }
    if (kind == ThingProgram) emptyPool(&((GlProgram *)thing)->pool);
    Thing **link = &gl->things;
    while (*link != thing) link = &(*link)->next;
    *link = thing->next;
    free(thing);
}
// Those that were only waiting for that; programs first, which may be the last to need a shader.
static void endUnneeded(void) {
    const Names *names = namesOf(ThingShader);
    for (int isShader = 0; isShader < 2; isShader++) for (GLuint name = 1; name < names->count; name++) {
        const Thing *thing = names->things[name];
        if (thing && thing->isGone && thing->kind == (isShader ? ThingShader : ThingProgram)) endNamed(name, thing->kind);
    }
}
static void endSeveral(GLsizei count, const GLuint *names, enum ThingKind kind) {
    SELF();
    if (count < 0) FAIL(GL_INVALID_VALUE);
    for (GLsizei index = 0; index < count; index++) endNamed(names[index], kind);
}
#define NAMES(Many, One, kind) \
    void glGen##Many(GLsizei count, GLuint *names) { makeSeveral(count, names, kind); } \
    void glDelete##Many(GLsizei count, const GLuint *names) { endSeveral(count, names, kind); } \
    GLboolean glIs##One(GLuint name) { SELF(0); return thingNamed(name, kind) != NULL; }
NAMES(Buffers, Buffer, ThingBuffer)
NAMES(VertexArrays, VertexArray, ThingArrays)
NAMES(Textures, Texture, ThingTexture)
NAMES(Samplers, Sampler, ThingSampler)
NAMES(Framebuffers, Framebuffer, ThingFramebuffer)
NAMES(Renderbuffers, Renderbuffer, ThingRenderbuffer)
NAMES(Queries, Query, ThingQuery)
NAMES(TransformFeedbacks, TransformFeedback, ThingTransform)

// To bind it: 0 is nothing; a name that is none is a mistake.
#define FIND(type, thing, name, kind) type *thing = thingNamed(name, kind); if (name && !thing) FAIL(GL_INVALID_OPERATION)

// The same of what a program may name as it likes.
#define FIND_OR_MAKE(type, thing, name, kind) type *thing = thingNamed(name, kind); if (name && !thing && !(thing = makeThing(name, kind, 0))) return

// How texts go to a program.
static void say(const char *text, GLsizei room, GLsizei *length, GLchar *to) {
    GLsizei count = text ? (GLsizei)strlen(text) : 0;
    if (count >= room) count = room > 0 ? room - 1 : 0;
    if (room > 0 && to) { if (count) memcpy(to, text, (size_t)count); to[count] = 0; }
    if (length) *length = count;
}
static GLint lengthOf(const char *text) { return text && *text ? (GLint)strlen(text) + 1 : 0; }     // with the zero at its end

// MARK: - State

GLenum glGetError(void) { SELF(0); GLenum error = (GLenum)gl->error; gl->error = 0; return error; }

static const char *const extensions[] = { "GL_EXT_color_buffer_float", "GL_EXT_color_buffer_half_float", "GL_OES_texture_float_linear", "GL_EXT_float_blend", "GL_EXT_texture_compression_s3tc", "GL_EXT_texture_compression_s3tc_srgb", "GL_EXT_texture_compression_rgtc" };
#define EXTENSIONS (sizeof extensions / sizeof extensions[0])
const GLubyte *glGetString(GLenum name) {
    static char all[400];
    SELF(NULL);
    switch (name) {
    case GL_VENDOR: return (const GLubyte *)"X51";
    case GL_RENDERER: return (const GLubyte *)(!hasCard() ? "X51, on the processor" : cardHost->name ? cardHost->name : cardHost->isDirect ? "X51, VideoCore VII" : "X51, Facet");
    case GL_VERSION: return (const GLubyte *)(gl->isDesktop ? "2.1 (X51)" : "OpenGL ES 3.0 (X51)");
    case GL_SHADING_LANGUAGE_VERSION: return (const GLubyte *)(gl->isDesktop ? "3.30 (X51)" : "OpenGL ES GLSL ES 3.00 (X51)");
    case GL_EXTENSIONS: if (!all[0]) for (size_t index = 0; index < EXTENSIONS; index++) { if (index) strcat(all, " "); strcat(all, extensions[index]); } return (const GLubyte *)all;
    default: glFail(gl, GL_INVALID_ENUM); return NULL;
    }
}
const GLubyte *glGetStringi(GLenum name, GLuint index) {
    SELF(NULL);
    if (name != GL_EXTENSIONS || index >= EXTENSIONS) { glFail(gl, name != GL_EXTENSIONS ? GL_INVALID_ENUM : GL_INVALID_VALUE); return NULL; }
    return (const GLubyte *)extensions[index];
}

#define MOST_NUMBERS 16
static int stateOf(Gl *gl, GLenum what, double *to) { // how many numbers; 0: it is not known
    int limit;
    const int *turned = switchFor(gl, (int)what);
    const Stencil *front = &gl->stencil[0], *back = &gl->stencil[1];
    #define ONE(value) to[0] = (double)(value); return 1
    #define NAME(thing) to[0] = nameOfThing(thing); return 1
    #define SEVERAL(from, count) for (int index = 0; index < (count); index++) to[index] = (double)(from)[index]; return count
    int count = desktopState((int)what, to);
    if (count) return count;
    if (glLimit((int)what, &limit)) { ONE(limit); }
    if (turned) { ONE(*turned != 0); }
    if (what >= GL_DRAW_BUFFER0 && what < GL_DRAW_BUFFER0 + COLORS) {
        int which = (int)(what - GL_DRAW_BUFFER0), own = gl->drawn ? gl->drawn->draws[which] : -1;
        ONE(gl->drawn ? own < 0 ? 0 : GL_COLOR_ATTACHMENT0 + own : !which && gl->ownDraw ? GL_BACK : 0);
    }
    switch (what) {
    case GL_MAJOR_VERSION: ONE(gl->isDesktop ? 2 : 3);
    case GL_MINOR_VERSION: ONE(gl->isDesktop);
    case GL_NUM_EXTENSIONS: ONE(EXTENSIONS);
    case GL_SHADER_COMPILER: case GL_DITHER: ONE(1);
    case GL_SAMPLE_COVERAGE: ONE(0);
    case GL_PRIMITIVE_RESTART_FIXED_INDEX: ONE(gl->breaks);
    case GL_NUM_COMPRESSED_TEXTURE_FORMATS: ONE(packedFormats(gl, to));
    case GL_COMPRESSED_TEXTURE_FORMATS: return packedFormats(gl, to);
    case GL_VIEWPORT: SEVERAL(gl->viewport, 4);
    case GL_SCISSOR_BOX: SEVERAL(gl->scissor, 4);
    case GL_MAX_VIEWPORT_DIMS: to[0] = to[1] = 8192; return 2;
    case GL_ALIASED_POINT_SIZE_RANGE: to[0] = 1; to[1] = 1024; return 2;
    case GL_ALIASED_LINE_WIDTH_RANGE: to[0] = 1; to[1] = 16; return 2;
    case GL_COLOR_CLEAR_VALUE: SEVERAL(gl->clearColor, 4);
    case GL_BLEND_COLOR: SEVERAL(gl->blendColor, 4);
    case GL_DEPTH_RANGE: SEVERAL(gl->depthRange, 2);
    case GL_COLOR_WRITEMASK: for (int index = 0; index < 4; index++) to[index] = gl->colorMask >> index & 1; return 4;
    case GL_DEPTH_CLEAR_VALUE: ONE(gl->clearDepth);
    case GL_DEPTH_WRITEMASK: ONE(gl->writesDepth);
    case GL_DEPTH_FUNC: ONE(gl->depthFunction);
    case GL_CULL_FACE_MODE: ONE(gl->culled);
    case GL_FRONT_FACE: ONE(gl->front);
    case GL_STENCIL_CLEAR_VALUE: ONE(gl->clearStencil);
    case GL_LINE_WIDTH: ONE(gl->lineWidth);
    case GL_POLYGON_OFFSET_FACTOR: ONE(gl->offsetFactor);
    case GL_POLYGON_OFFSET_UNITS: ONE(gl->offsetUnits);
    case GL_BLEND_SRC_RGB: ONE(gl->blendFrom[0]);
    case GL_BLEND_DST_RGB: ONE(gl->blendTo[0]);
    case GL_BLEND_SRC_ALPHA: ONE(gl->blendFrom[1]);
    case GL_BLEND_DST_ALPHA: ONE(gl->blendTo[1]);
    case GL_BLEND_EQUATION_RGB: ONE(gl->blendEquation[0]);
    case GL_BLEND_EQUATION_ALPHA: ONE(gl->blendEquation[1]);
    case GL_STENCIL_FUNC: ONE(front->function);
    case GL_STENCIL_REF: ONE(front->reference);
    case GL_STENCIL_VALUE_MASK: ONE((uint32_t)front->reads);
    case GL_STENCIL_WRITEMASK: ONE((uint32_t)front->writes);
    case GL_STENCIL_FAIL: ONE(front->fails);
    case GL_STENCIL_PASS_DEPTH_FAIL: ONE(front->depthFails);
    case GL_STENCIL_PASS_DEPTH_PASS: ONE(front->passes);
    case GL_STENCIL_BACK_FUNC: ONE(back->function);
    case GL_STENCIL_BACK_REF: ONE(back->reference);
    case GL_STENCIL_BACK_VALUE_MASK: ONE((uint32_t)back->reads);
    case GL_STENCIL_BACK_WRITEMASK: ONE((uint32_t)back->writes);
    case GL_STENCIL_BACK_FAIL: ONE(back->fails);
    case GL_STENCIL_BACK_PASS_DEPTH_FAIL: ONE(back->depthFails);
    case GL_STENCIL_BACK_PASS_DEPTH_PASS: ONE(back->passes);
    case GL_ACTIVE_TEXTURE: ONE(GL_TEXTURE0 + gl->unit);
    case GL_UNPACK_ALIGNMENT: ONE(gl->unpackAlignment);
    case GL_UNPACK_ROW_LENGTH: ONE(gl->unpackRow);
    case GL_UNPACK_IMAGE_HEIGHT: ONE(gl->unpackHeight);
    case GL_UNPACK_SKIP_PIXELS: ONE(gl->unpackSkip[0]);
    case GL_UNPACK_SKIP_ROWS: ONE(gl->unpackSkip[1]);
    case GL_UNPACK_SKIP_IMAGES: ONE(gl->unpackSkip[2]);
    case GL_PACK_ALIGNMENT: ONE(gl->packAlignment);
    case GL_PACK_ROW_LENGTH: ONE(gl->packRow);
    case GL_PACK_SKIP_PIXELS: ONE(gl->packSkip[0]);
    case GL_PACK_SKIP_ROWS: ONE(gl->packSkip[1]);
    case GL_SAMPLES: ONE(gl->color.samples > 1 ? gl->color.samples : 0);
    case GL_SAMPLE_BUFFERS: ONE(gl->color.samples > 1);
    case GL_ALPHA_BITS: ONE(gl->hasAlpha ? 8 : 0);
    case GL_DEPTH_BITS: ONE(gl->hasDepth ? 24 : 0);
    case GL_STENCIL_BITS: ONE(gl->hasStencil ? 8 : 0);
    case GL_READ_BUFFER: ONE(gl->read ? gl->read->reads < 0 ? 0 : GL_COLOR_ATTACHMENT0 + gl->read->reads : gl->ownRead ? GL_BACK : 0);
    case GL_CURRENT_PROGRAM: NAME(gl->program);
    case GL_ARRAY_BUFFER_BINDING: NAME(gl->arrayBuffer);
    case GL_ELEMENT_ARRAY_BUFFER_BINDING: NAME(gl->arrays->elements);
    case GL_PIXEL_PACK_BUFFER_BINDING: NAME(gl->packBuffer);
    case GL_PIXEL_UNPACK_BUFFER_BINDING: NAME(gl->unpackBuffer);
    case GL_UNIFORM_BUFFER_BINDING: NAME(gl->uniformBuffer);
    case GL_COPY_READ_BUFFER_BINDING: NAME(gl->copyRead);
    case GL_COPY_WRITE_BUFFER_BINDING: NAME(gl->copyWrite);
    case GL_TRANSFORM_FEEDBACK_BUFFER_BINDING: NAME(gl->transformBuffer);
    case GL_SHADER_STORAGE_BUFFER_BINDING: NAME(gl->storageBuffer);
    case GL_DISPATCH_INDIRECT_BUFFER_BINDING: NAME(gl->indirectBuffer);
    case GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS: ONE(STORAGE_BINDINGS);
    case GL_MAX_COMPUTE_SHADER_STORAGE_BLOCKS: case GL_MAX_COMBINED_SHADER_STORAGE_BLOCKS: ONE(SHADER_STORAGES);
    case GL_MAX_VERTEX_SHADER_STORAGE_BLOCKS: case GL_MAX_FRAGMENT_SHADER_STORAGE_BLOCKS: ONE(0);
    case GL_MAX_SHADER_STORAGE_BLOCK_SIZE: ONE(ANY_LENGTH);
    case GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT: ONE(4);
    case GL_MAX_COMPUTE_WORK_GROUP_INVOCATIONS: ONE(GROUP_LARGEST);
    case GL_MAX_COMPUTE_SHARED_MEMORY_SIZE: ONE(SHARED_WORDS * 4);
    case GL_MAX_COMPUTE_UNIFORM_BLOCKS: ONE(12);
    case GL_MAX_COMPUTE_TEXTURE_IMAGE_UNITS: ONE(16);
    case GL_MAX_UNIFORM_LOCATIONS: ONE(1024);
    case GL_MAX_IMAGE_UNITS: case GL_MAX_COMPUTE_IMAGE_UNIFORMS: case GL_MAX_COMBINED_IMAGE_UNIFORMS: ONE(IMAGE_UNITS);
    case GL_MAX_VERTEX_IMAGE_UNIFORMS: case GL_MAX_FRAGMENT_IMAGE_UNIFORMS: ONE(0);
    case GL_TRANSFORM_FEEDBACK_BINDING: NAME(gl->transform);
    case GL_TRANSFORM_FEEDBACK_ACTIVE: ONE(gl->transform->isActive);
    case GL_TRANSFORM_FEEDBACK_PAUSED: ONE(gl->transform->isPaused);
    case GL_VERTEX_ARRAY_BINDING: NAME(gl->arrays);
    case GL_DRAW_FRAMEBUFFER_BINDING: NAME(gl->drawn);
    case GL_READ_FRAMEBUFFER_BINDING: NAME(gl->read);
    case GL_RENDERBUFFER_BINDING: NAME(gl->renderbuffer);
    case GL_TEXTURE_BINDING_2D: NAME(gl->units[gl->unit].flat);
    case GL_TEXTURE_BINDING_3D: NAME(gl->units[gl->unit].deep);
    case GL_TEXTURE_BINDING_2D_ARRAY: NAME(gl->units[gl->unit].layers);
    case GL_TEXTURE_BINDING_CUBE_MAP: NAME(gl->units[gl->unit].cube);
    case GL_SAMPLER_BINDING: NAME(gl->units[gl->unit].sampler);
    default: if (!isDesktopSwitch((int)what)) return 0; ONE(isDesktopOn((int)what));
    }
}
#define TELL(Type, type, change) void glGet##Type##v(GLenum name, type *values) { \
    SELF(); \
    double own[MOST_NUMBERS]; \
    int count = stateOf(gl, name, own); \
    if (!count) FAIL(GL_INVALID_ENUM); \
    for (int index = 0; index < count; index++) { double value = own[index]; values[index] = (type)(change); } \
}
TELL(Integer, GLint, (int64_t)floor(value + 0.5))
TELL(Integer64, GLint64, floor(value + 0.5))
TELL(Float, GLfloat, value)
TELL(Boolean, GLboolean, value != 0)
typedef double GLdouble;
void glGetDoublev(GLenum name, GLdouble *values);
TELL(Double, GLdouble, value)
void glGetInteger64i_v(GLenum name, GLuint index, GLint64 *values) {
    SELF();
    if (name == GL_MAX_COMPUTE_WORK_GROUP_COUNT || name == GL_MAX_COMPUTE_WORK_GROUP_SIZE) { if (index > 2) FAIL(GL_INVALID_VALUE); *values = name == GL_MAX_COMPUTE_WORK_GROUP_COUNT ? 65535 : GROUP_LARGEST; return; }
    if ((name >= GL_IMAGE_BINDING_NAME && name <= GL_IMAGE_BINDING_ACCESS) || name == GL_IMAGE_BINDING_FORMAT) {
        if (index >= IMAGE_UNITS) FAIL(GL_INVALID_VALUE);
        const GlImage *image = &gl->images[index];
        *values = name == GL_IMAGE_BINDING_NAME ? (GLint64)nameOfThing(image->texture) : name == GL_IMAGE_BINDING_LEVEL ? image->level : name == GL_IMAGE_BINDING_LAYERED ? image->isLayered : name == GL_IMAGE_BINDING_LAYER ? image->layer : name == GL_IMAGE_BINDING_ACCESS ? image->access : image->format;
        return;
    }
    int isStorage = name == GL_SHADER_STORAGE_BUFFER_BINDING || name == GL_SHADER_STORAGE_BUFFER_START || name == GL_SHADER_STORAGE_BUFFER_SIZE;
    int isTransform = name == GL_TRANSFORM_FEEDBACK_BUFFER_BINDING || name == GL_TRANSFORM_FEEDBACK_BUFFER_START || name == GL_TRANSFORM_FEEDBACK_BUFFER_SIZE;
    if (!isTransform && !isStorage && name != GL_UNIFORM_BUFFER_BINDING && name != GL_UNIFORM_BUFFER_START && name != GL_UNIFORM_BUFFER_SIZE) FAIL(GL_INVALID_ENUM);
    if (index >= (isTransform ? CAPTURES : isStorage ? STORAGE_BINDINGS : UNIFORM_BINDINGS)) FAIL(GL_INVALID_VALUE);
    const GlPart *part = isTransform ? &gl->transform->parts[index] : isStorage ? &gl->storageBindings[index] : &gl->uniformBindings[index];
    *values = name == GL_UNIFORM_BUFFER_BINDING || name == GL_SHADER_STORAGE_BUFFER_BINDING || name == GL_TRANSFORM_FEEDBACK_BUFFER_BINDING ? (GLint64)nameOfThing(part->buffer) : (GLint64)(name == GL_UNIFORM_BUFFER_START || name == GL_SHADER_STORAGE_BUFFER_START || name == GL_TRANSFORM_FEEDBACK_BUFFER_START ? part->offset : part->size);
}
void glGetIntegeri_v(GLenum name, GLuint index, GLint *values) { GLint64 value = *values; glGetInteger64i_v(name, index, &value); *values = (GLint)value; }

static void turn(GLenum what, int isOn);
static void play_turn(const Word *words) { turn((GLenum)words[0].u, (int)words[1].i); }
static void turn(GLenum what, int isOn) {
    SELF();
    NOTE(play_turn, { .u = what }, { .i = isOn });
    int *place = switchFor(gl, (int)what);
    if (place) *place = isOn;
    else if (what == GL_PRIMITIVE_RESTART_FIXED_INDEX) gl->breaks = isOn;
    else if (what != GL_SAMPLE_COVERAGE && what != GL_DITHER && !turnDesktop((int)what, isOn)) FAIL(GL_INVALID_ENUM);
}
void glEnable(GLenum what) { turn(what, 1); }
void glDisable(GLenum what) { turn(what, 0); }
GLboolean glIsEnabled(GLenum what) { SELF(0); const int *place = switchFor(gl, (int)what); return place ? *place != 0 : (what == GL_PRIMITIVE_RESTART_FIXED_INDEX && gl->breaks) || isDesktopOn((int)what); }
void glHint(GLenum target, GLenum mode) { (void)target; (void)mode; }
void glFlush(void) {}
void glFinish(void) {}              // whoever looks at something waits for it by himself
static void play_glCullFace(const Word *words) { glCullFace((GLenum)words[0].u); }
void glCullFace(GLenum mode) { SELF(); NOTE(play_glCullFace, { .u = mode }); if (mode != GL_FRONT && mode != GL_BACK && mode != GL_FRONT_AND_BACK) FAIL(GL_INVALID_ENUM); gl->culled = (int)mode; }
static void play_glFrontFace(const Word *words) { glFrontFace((GLenum)words[0].u); }
void glFrontFace(GLenum mode) { SELF(); NOTE(play_glFrontFace, { .u = mode }); if (mode != GL_CW && mode != GL_CCW) FAIL(GL_INVALID_ENUM); gl->front = (int)mode; }
static void play_glDepthFunc(const Word *words) { glDepthFunc((GLenum)words[0].u); }
void glDepthFunc(GLenum function) { SELF(); NOTE(play_glDepthFunc, { .u = function }); if (function < GL_NEVER || function > GL_ALWAYS) FAIL(GL_INVALID_ENUM); gl->depthFunction = (int)function; }
static void play_glDepthMask(const Word *words) { glDepthMask((GLboolean)words[0].u); }
void glDepthMask(GLboolean writes) { SELF(); NOTE(play_glDepthMask, { .u = writes }); gl->writesDepth = writes != 0; }
static void play_glDepthRangef(const Word *words) { glDepthRangef((GLfloat)words[0].f, (GLfloat)words[1].f); }
void glDepthRangef(GLfloat near, GLfloat far) { SELF(); NOTE(play_glDepthRangef, { .f = near }, { .f = far }); gl->depthRange[0] = mostOf(0, leastOf(1, near)); gl->depthRange[1] = mostOf(0, leastOf(1, far)); }
static void play_glColorMask(const Word *words) { glColorMask((GLboolean)words[0].u, (GLboolean)words[1].u, (GLboolean)words[2].u, (GLboolean)words[3].u); }
void glColorMask(GLboolean red, GLboolean green, GLboolean blue, GLboolean alpha) { SELF(); NOTE(play_glColorMask, { .u = red }, { .u = green }, { .u = blue }, { .u = alpha }); gl->colorMask = (red != 0) | (green != 0) << 1 | (blue != 0) << 2 | (alpha != 0) << 3; }
static void play_glClearColor(const Word *words) { glClearColor((GLfloat)words[0].f, (GLfloat)words[1].f, (GLfloat)words[2].f, (GLfloat)words[3].f); }
void glClearColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) { SELF(); NOTE(play_glClearColor, { .f = red }, { .f = green }, { .f = blue }, { .f = alpha }); const float four[4] = { red, green, blue, alpha }; memcpy(gl->clearColor, four, sizeof four); }
static void play_glClearDepthf(const Word *words) { glClearDepthf((GLfloat)words[0].f); }
void glClearDepthf(GLfloat depth) { SELF(); NOTE(play_glClearDepthf, { .f = depth }); gl->clearDepth = mostOf(0, leastOf(1, depth)); }
static void play_glClearStencil(const Word *words) { glClearStencil((GLint)words[0].i); }
void glClearStencil(GLint stencil) { SELF(); NOTE(play_glClearStencil, { .i = stencil }); gl->clearStencil = stencil; }
static void play_glBlendColor(const Word *words) { glBlendColor((GLfloat)words[0].f, (GLfloat)words[1].f, (GLfloat)words[2].f, (GLfloat)words[3].f); }
void glBlendColor(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha) { SELF(); NOTE(play_glBlendColor, { .f = red }, { .f = green }, { .f = blue }, { .f = alpha }); const float four[4] = { red, green, blue, alpha }; memcpy(gl->blendColor, four, sizeof four); }
static void play_glBlendEquationSeparate(const Word *words) { glBlendEquationSeparate((GLenum)words[0].u, (GLenum)words[1].u); }
void glBlendEquationSeparate(GLenum colors, GLenum alpha) { SELF(); NOTE(play_glBlendEquationSeparate, { .u = colors }, { .u = alpha }); gl->blendEquation[0] = (int)colors; gl->blendEquation[1] = (int)alpha; }
void glBlendEquation(GLenum mode) { glBlendEquationSeparate(mode, mode); }
static void play_glBlendFuncSeparate(const Word *words) { glBlendFuncSeparate((GLenum)words[0].u, (GLenum)words[1].u, (GLenum)words[2].u, (GLenum)words[3].u); }
void glBlendFuncSeparate(GLenum sourceColors, GLenum destinationColors, GLenum sourceAlpha, GLenum destinationAlpha) { SELF(); NOTE(play_glBlendFuncSeparate, { .u = sourceColors }, { .u = destinationColors }, { .u = sourceAlpha }, { .u = destinationAlpha }); gl->blendFrom[0] = (int)sourceColors; gl->blendTo[0] = (int)destinationColors; gl->blendFrom[1] = (int)sourceAlpha; gl->blendTo[1] = (int)destinationAlpha; }
void glBlendFunc(GLenum source, GLenum destination) { glBlendFuncSeparate(source, destination, source, destination); }
static void play_glPolygonOffset(const Word *words) { glPolygonOffset((GLfloat)words[0].f, (GLfloat)words[1].f); }
void glPolygonOffset(GLfloat factor, GLfloat units) { SELF(); NOTE(play_glPolygonOffset, { .f = factor }, { .f = units }); gl->offsetFactor = factor; gl->offsetUnits = units; }
static void play_glLineWidth(const Word *words) { glLineWidth((GLfloat)words[0].f); }
void glLineWidth(GLfloat width) { SELF(); NOTE(play_glLineWidth, { .f = width }); if (!(width > 0)) FAIL(GL_INVALID_VALUE); gl->lineWidth = width; }
void glSampleCoverage(GLfloat value, GLboolean invert) { (void)value; (void)invert; }
static void setArea(int *to, GLint x, GLint y, GLsizei width, GLsizei height) { SELF(); if (width < 0 || height < 0) FAIL(GL_INVALID_VALUE); to[0] = x; to[1] = y; to[2] = width > 16384 ? 16384 : width; to[3] = height > 16384 ? 16384 : height; }
static void play_glViewport(const Word *words) { glViewport((GLint)words[0].i, (GLint)words[1].i, (GLsizei)words[2].i, (GLsizei)words[3].i); }
void glViewport(GLint x, GLint y, GLsizei width, GLsizei height) { SELF(); NOTE(play_glViewport, { .i = x }, { .i = y }, { .i = width }, { .i = height }); setArea(gl->viewport, x, y, width, height); }
static void play_glScissor(const Word *words) { glScissor((GLint)words[0].i, (GLint)words[1].i, (GLsizei)words[2].i, (GLsizei)words[3].i); }
void glScissor(GLint x, GLint y, GLsizei width, GLsizei height) { SELF(); NOTE(play_glScissor, { .i = x }, { .i = y }, { .i = width }, { .i = height }); setArea(gl->scissor, x, y, width, height); }

#define EACH_SIDE(side) SELF(); if (side != GL_FRONT && side != GL_BACK && side != GL_FRONT_AND_BACK) FAIL(GL_INVALID_ENUM); for (int back = 0; back < 2; back++) if (side == GL_FRONT_AND_BACK || (side == GL_BACK) == back)
static void play_glStencilFuncSeparate(const Word *words) { glStencilFuncSeparate((GLenum)words[0].u, (GLenum)words[1].u, (GLint)words[2].i, (GLuint)words[3].u); }
void glStencilFuncSeparate(GLenum side, GLenum function, GLint reference, GLuint mask) { NOTE(play_glStencilFuncSeparate, { .u = side }, { .u = function }, { .i = reference }, { .u = mask }); EACH_SIDE(side) { Stencil *own = &gl->stencil[back]; own->function = (int)function; own->reference = reference; own->reads = (int)mask; } }
static void play_glStencilMaskSeparate(const Word *words) { glStencilMaskSeparate((GLenum)words[0].u, (GLuint)words[1].u); }
void glStencilMaskSeparate(GLenum side, GLuint mask) { NOTE(play_glStencilMaskSeparate, { .u = side }, { .u = mask }); EACH_SIDE(side) gl->stencil[back].writes = (int)mask; }
static void play_glStencilOpSeparate(const Word *words) { glStencilOpSeparate((GLenum)words[0].u, (GLenum)words[1].u, (GLenum)words[2].u, (GLenum)words[3].u); }
void glStencilOpSeparate(GLenum side, GLenum fails, GLenum depthFails, GLenum passes) { NOTE(play_glStencilOpSeparate, { .u = side }, { .u = fails }, { .u = depthFails }, { .u = passes }); EACH_SIDE(side) { Stencil *own = &gl->stencil[back]; own->fails = (int)fails; own->depthFails = (int)depthFails; own->passes = (int)passes; } }
void glStencilFunc(GLenum function, GLint reference, GLuint mask) { glStencilFuncSeparate(GL_FRONT_AND_BACK, function, reference, mask); }
void glStencilMask(GLuint mask) { glStencilMaskSeparate(GL_FRONT_AND_BACK, mask); }
void glStencilOp(GLenum fails, GLenum depthFails, GLenum passes) { glStencilOpSeparate(GL_FRONT_AND_BACK, fails, depthFails, passes); }

void glPixelStorei(GLenum name, GLint value) {
    SELF();
    int isAlignment = name == GL_UNPACK_ALIGNMENT || name == GL_PACK_ALIGNMENT, *place;
    switch (name) {
    case GL_UNPACK_ALIGNMENT: place = &gl->unpackAlignment; break;
    case GL_UNPACK_ROW_LENGTH: place = &gl->unpackRow; break;
    case GL_UNPACK_IMAGE_HEIGHT: place = &gl->unpackHeight; break;
    case GL_UNPACK_SKIP_PIXELS: place = &gl->unpackSkip[0]; break;
    case GL_UNPACK_SKIP_ROWS: place = &gl->unpackSkip[1]; break;
    case GL_UNPACK_SKIP_IMAGES: place = &gl->unpackSkip[2]; break;
    case GL_PACK_ALIGNMENT: place = &gl->packAlignment; break;
    case GL_PACK_ROW_LENGTH: place = &gl->packRow; break;
    case GL_PACK_SKIP_PIXELS: place = &gl->packSkip[0]; break;
    case GL_PACK_SKIP_ROWS: place = &gl->packSkip[1]; break;
    default: FAIL(GL_INVALID_ENUM);
    }
    if (value < 0 || (isAlignment && value != 1 && value != 2 && value != 4 && value != 8)) FAIL(GL_INVALID_VALUE);
    *place = value;
}

// MARK: - Buffers

void glBindBuffer(GLenum target, GLuint name) { SELF(); GlBuffer **place = bufferFor(gl, (int)target); if (!place) FAIL(GL_INVALID_ENUM); FIND_OR_MAKE(GlBuffer, buffer, name, ThingBuffer); *place = buffer; }
static void bindPart(GLenum target, GLuint index, GLuint name, GLintptr offset, GLsizeiptr size, int isPart) {
    SELF();
    int isTransform = target == GL_TRANSFORM_FEEDBACK_BUFFER, isStorage = target == GL_SHADER_STORAGE_BUFFER;
    if (!isTransform && !isStorage && target != GL_UNIFORM_BUFFER) FAIL(GL_INVALID_ENUM);
    if (index >= (isTransform ? CAPTURES : isStorage ? STORAGE_BINDINGS : UNIFORM_BINDINGS) || (name && isPart && (offset < 0 || size <= 0 || ((isTransform || isStorage) && (offset % 4 || size % 4))))) FAIL(GL_INVALID_VALUE);
    if (isTransform && gl->transform->isActive) FAIL(GL_INVALID_OPERATION);
    FIND_OR_MAKE(GlBuffer, buffer, name, ThingBuffer);
    if (isTransform) gl->transformBuffer = buffer; else if (isStorage) gl->storageBuffer = buffer; else gl->uniformBuffer = buffer;
    *(isTransform ? &gl->transform->parts[index] : isStorage ? &gl->storageBindings[index] : &gl->uniformBindings[index]) = (GlPart){ buffer, (size_t)offset, (size_t)size };
}
void glBindBufferBase(GLenum target, GLuint index, GLuint buffer) { bindPart(target, index, buffer, 0, 0, 0); }
void glBindBufferRange(GLenum target, GLuint index, GLuint buffer, GLintptr offset, GLsizeiptr size) { bindPart(target, index, buffer, offset, size, 1); }

// The buffer that is bound there, for a part of it; NULL: that is a mistake, and said.
static GlBuffer *partOf(Gl *gl, GLenum target, GLintptr offset, GLsizeiptr size) {
    GlBuffer **place = bufferFor(gl, (int)target);
    if (!place) { glFail(gl, GL_INVALID_ENUM); return NULL; }
    if (!*place) { glFail(gl, GL_INVALID_OPERATION); return NULL; }
    if (offset < 0 || size < 0 || (size_t)offset > (*place)->length || (size_t)size > (*place)->length - (size_t)offset) { glFail(gl, GL_INVALID_VALUE); return NULL; }
    return *place;
}
void glBufferData(GLenum target, GLsizeiptr size, const void *data, GLenum usage) {
    SELF();
    if (size < 0) FAIL(GL_INVALID_VALUE);
    GlBuffer *buffer = partOf(gl, target, 0, 0);
    if (!buffer) return;
    uint8_t *own = (size_t)size < ANY_LENGTH ? calloc(1, (size_t)size + 1) : NULL;
    if (!own) FAIL(GL_OUT_OF_MEMORY);
    if (data) memcpy(own, data, (size_t)size);
    free(buffer->bytes);
    buffer->bytes = own;
    buffer->length = (size_t)size;
    buffer->isSent = buffer->isOnCard = 0;
    buffer->usage = (int)usage;
}
void glBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, const void *data) { SELF(); GlBuffer *buffer = partOf(gl, target, offset, size); if (!buffer || !size) return; useBufferHere(buffer, 1); memcpy(buffer->bytes + offset, data, (size_t)size); }
void glCopyBufferSubData(GLenum from, GLenum to, GLintptr fromOffset, GLintptr toOffset, GLsizeiptr size) {
    SELF();
    GlBuffer *source = partOf(gl, from, fromOffset, size);
    GlBuffer *aim = source ? partOf(gl, to, toOffset, size) : NULL;
    if (!aim || !size) return;
    if (source == aim && fromOffset < toOffset + size && toOffset < fromOffset + size) FAIL(GL_INVALID_VALUE);
    useBufferHere(source, 0);
    useBufferHere(aim, 1);
    memcpy(aim->bytes + toOffset, source->bytes + fromOffset, (size_t)size);
}
// It is always here, so a program can have the thing itself.
void *glMapBufferRange(GLenum target, GLintptr offset, GLsizeiptr length, GLbitfield access) {
    SELF(NULL);
    GlBuffer *buffer = partOf(gl, target, offset, length);
    if (!buffer) return NULL;
    if (!length || !(access & (GL_MAP_READ_BIT | GL_MAP_WRITE_BIT))) { glFail(gl, GL_INVALID_OPERATION); return NULL; }
    int isWritten = (access & GL_MAP_WRITE_BIT) != 0;
    if (isWritten && access & GL_MAP_INVALIDATE_BUFFER_BIT) buffer->isOnCard = 0;      // nobody wants what is there
    useBufferHere(buffer, isWritten);
    buffer->isMapped = isWritten;
    return buffer->bytes + offset;
}
void glFlushMappedBufferRange(GLenum target, GLintptr offset, GLsizeiptr length) { SELF(); GlBuffer *buffer = partOf(gl, target, offset, length); if (buffer) buffer->isSent = 0; }
GLboolean glUnmapBuffer(GLenum target) { SELF(0); GlBuffer *buffer = partOf(gl, target, 0, 0); if (buffer) { if (buffer->isMapped) buffer->isSent = 0; buffer->isMapped = 0; } return buffer != NULL; }
void glGetBufferParameteriv(GLenum target, GLenum name, GLint *value) {
    SELF();
    if (name != GL_BUFFER_SIZE && name != GL_BUFFER_USAGE) FAIL(GL_INVALID_ENUM);
    const GlBuffer *buffer = partOf(gl, target, 0, 0);
    if (buffer) *value = name == GL_BUFFER_SIZE ? (GLint)buffer->length : buffer->usage;
}

// MARK: - Attributes

void glBindVertexArray(GLuint name) { SELF(); FIND(GlArrays, arrays, name, ThingArrays); gl->arrays = arrays ? arrays : gl->ownArrays; }
static void useAttribute(GLuint index, int isOn) { SELF(); if (index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE); gl->arrays->arrays[index].isOn = isOn; }
void glEnableVertexAttribArray(GLuint index) { useAttribute(index, 1); }
void glDisableVertexAttribArray(GLuint index) { useAttribute(index, 0); }
static void pointAttribute(GLuint index, GLint size, GLenum type, int isNormal, int isWhole, GLsizei stride, const void *pointer) {
    SELF();
    int isPacked = type == GL_INT_2_10_10_10_REV || type == GL_UNSIGNED_INT_2_10_10_10_REV;
    if (index >= ATTRIBUTES || size < 1 || size > 4 || stride < 0) FAIL(GL_INVALID_VALUE);
    if (!(type >= GL_BYTE && type <= (isWhole ? GL_UNSIGNED_INT : GL_FLOAT)) && (isWhole || (type != GL_HALF_FLOAT && !isPacked))) FAIL(GL_INVALID_ENUM);
    if ((isPacked && size != 4) || (!gl->arrayBuffer && pointer && gl->arrays != gl->ownArrays && !gl->isDesktop)) FAIL(GL_INVALID_OPERATION);      // only without an array of its own they may be in a program's memory
    GlArray *array = &gl->arrays->arrays[index];
    array->size = size; array->type = (int)type; array->stride = stride; array->isWhole = isWhole; array->isNormal = isNormal;
    array->offset = (size_t)(uintptr_t)pointer;
    array->buffer = gl->arrayBuffer;
    array->isHere = !gl->arrayBuffer && pointer;
}
void glVertexAttribPointer(GLuint index, GLint size, GLenum type, GLboolean normalized, GLsizei stride, const void *pointer) { pointAttribute(index, size, type, normalized != 0, 0, stride, pointer); }
void glVertexAttribIPointer(GLuint index, GLint size, GLenum type, GLsizei stride, const void *pointer) { pointAttribute(index, size, type, 0, 1, stride, pointer); }
void glVertexAttribDivisor(GLuint index, GLuint divisor) { SELF(); if (index >= ATTRIBUTES || divisor > 0x7FFFFFFF) FAIL(GL_INVALID_VALUE); gl->arrays->arrays[index].divisor = (int)divisor; }
static void fixAttribute(GLuint index, Word x, Word y, Word z, Word w, enum BasicKind kind) { SELF(); if (index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE); const Word four[4] = { x, y, z, w }; if (gl->isDesktop && kind == KindFloat) { giveAttribute((int)index, &four[0].f); return; } memcpy(gl->fixed[index], four, sizeof four); gl->fixedKinds[index] = kind; }
void glVertexAttrib4f(GLuint index, GLfloat x, GLfloat y, GLfloat z, GLfloat w) { fixAttribute(index, (Word){ .f = x }, (Word){ .f = y }, (Word){ .f = z }, (Word){ .f = w }, KindFloat); }
void glVertexAttrib3f(GLuint index, GLfloat x, GLfloat y, GLfloat z) { glVertexAttrib4f(index, x, y, z, 1); }
void glVertexAttrib2f(GLuint index, GLfloat x, GLfloat y) { glVertexAttrib4f(index, x, y, 0, 1); }
void glVertexAttrib1f(GLuint index, GLfloat x) { glVertexAttrib4f(index, x, 0, 0, 1); }
void glVertexAttrib4fv(GLuint index, const GLfloat *v) { glVertexAttrib4f(index, v[0], v[1], v[2], v[3]); }
void glVertexAttrib3fv(GLuint index, const GLfloat *v) { glVertexAttrib4f(index, v[0], v[1], v[2], 1); }
void glVertexAttrib2fv(GLuint index, const GLfloat *v) { glVertexAttrib4f(index, v[0], v[1], 0, 1); }
void glVertexAttrib1fv(GLuint index, const GLfloat *v) { glVertexAttrib4f(index, v[0], 0, 0, 1); }
void glVertexAttribI4i(GLuint index, GLint x, GLint y, GLint z, GLint w) { fixAttribute(index, (Word){ .i = x }, (Word){ .i = y }, (Word){ .i = z }, (Word){ .i = w }, KindWhole); }
void glVertexAttribI4iv(GLuint index, const GLint *v) { glVertexAttribI4i(index, v[0], v[1], v[2], v[3]); }
void glVertexAttribI4ui(GLuint index, GLuint x, GLuint y, GLuint z, GLuint w) { fixAttribute(index, (Word){ .u = x }, (Word){ .u = y }, (Word){ .u = z }, (Word){ .u = w }, KindUnsigned); }
void glVertexAttribI4uiv(GLuint index, const GLuint *v) { glVertexAttribI4ui(index, v[0], v[1], v[2], v[3]); }

static int attributeState(Gl *gl, GLuint index, GLenum name, double *to) { // how many numbers; 0: it is a mistake, and said
    if (index >= ATTRIBUTES) { glFail(gl, GL_INVALID_VALUE); return 0; }
    const GlArray *array = &gl->arrays->arrays[index];
    switch (name) {
    case GL_VERTEX_ATTRIB_ARRAY_ENABLED: ONE(array->isOn);
    case GL_VERTEX_ATTRIB_ARRAY_SIZE: ONE(array->size);
    case GL_VERTEX_ATTRIB_ARRAY_STRIDE: ONE(array->stride);
    case GL_VERTEX_ATTRIB_ARRAY_TYPE: ONE(array->type);
    case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: ONE(array->isNormal);
    case GL_VERTEX_ATTRIB_ARRAY_INTEGER: ONE(array->isWhole);
    case GL_VERTEX_ATTRIB_ARRAY_DIVISOR: ONE(array->divisor);
    case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: NAME(array->buffer);
    case GL_CURRENT_VERTEX_ATTRIB: for (int part = 0; part < 4; part++) { Word own = gl->fixed[index][part]; to[part] = gl->fixedKinds[index] == KindFloat ? (double)own.f : gl->fixedKinds[index] == KindWhole ? (double)own.i : (double)own.u; } return 4;
    default: glFail(gl, GL_INVALID_ENUM); return 0;
    }
}
void glGetVertexAttribiv(GLuint index, GLenum name, GLint *values) { SELF(); double own[4]; int count = attributeState(gl, index, name, own); for (int part = 0; part < count; part++) values[part] = (GLint)(int64_t)own[part]; }
void glGetVertexAttribfv(GLuint index, GLenum name, GLfloat *values) { SELF(); double own[4]; int count = attributeState(gl, index, name, own); for (int part = 0; part < count; part++) values[part] = (GLfloat)own[part]; }
void glGetVertexAttribPointerv(GLuint index, GLenum name, void **pointer) { SELF(); if (index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE); if (name != GL_VERTEX_ATTRIB_ARRAY_POINTER) FAIL(GL_INVALID_ENUM); *pointer = (void *)(uintptr_t)gl->arrays->arrays[index].offset; }

// MARK: - Programs

// What is asked about has to be there, or that is a mistake.
#define NEED(type, thing, name, kind) type *thing = thingNamed(name, kind); if (!thing) FAIL(GL_INVALID_VALUE)

GLuint glCreateShader(GLenum type) { SELF(0); if (type != GL_VERTEX_SHADER && type != GL_FRAGMENT_SHADER && type != GL_COMPUTE_SHADER) { glFail(gl, GL_INVALID_ENUM); return 0; } return makeNamed(ThingShader, (int)type); }
void glDeleteShader(GLuint shader) { SELF(); endNamed(shader, ThingShader); }
GLboolean glIsShader(GLuint shader) { SELF(0); return thingNamed(shader, ThingShader) != NULL; }
void glShaderSource(GLuint name, GLsizei count, const GLchar *const *texts, const GLint *lengths) {
    SELF();
    NEED(GlShader, shader, name, ThingShader);
    if (count < 0) FAIL(GL_INVALID_VALUE);
    size_t length = 0;
    for (GLsizei index = 0; index < count; index++) length += lengths && lengths[index] >= 0 ? (size_t)lengths[index] : strlen(texts[index]);
    char *all = malloc(length + 1), *to = all;
    if (!all) FAIL(GL_OUT_OF_MEMORY);
    for (GLsizei index = 0; index < count; index++) { size_t own = lengths && lengths[index] >= 0 ? (size_t)lengths[index] : strlen(texts[index]); memcpy(to, texts[index], own); to += own; }
    *to = 0;
    free(shader->source);
    shader->source = all;
}
void glCompileShader(GLuint name) {
    SELF();
    NEED(GlShader, shader, name, ThingShader);
    freeShader(shader->shader);
    shader->isKept = 0;
    shader->shader = readShader(shader->source ? shader->source : "", shader->type == GL_FRAGMENT_SHADER ? PixelShader : shader->type == GL_COMPUTE_SHADER ? ComputeShader : CornerShader, gl->isDesktop ? 3 : 2);
    if (!shader->shader) FAIL(GL_OUT_OF_MEMORY);
}
void glGetShaderiv(GLuint name, GLenum what, GLint *value) {
    SELF();
    NEED(const GlShader, shader, name, ThingShader);
    switch (what) {
    case GL_SHADER_TYPE: *value = shader->type; break;
    case GL_DELETE_STATUS: *value = shader->thing.isGone; break;
    case GL_COMPILE_STATUS: *value = shader->shader && !shader->shader->problem; break;
    case GL_INFO_LOG_LENGTH: *value = shader->shader ? lengthOf(shader->shader->problem) : 0; break;
    case GL_SHADER_SOURCE_LENGTH: *value = lengthOf(shader->source); break;
    default: FAIL(GL_INVALID_ENUM);
    }
}
void glGetShaderInfoLog(GLuint name, GLsizei room, GLsizei *length, GLchar *text) { SELF(); NEED(const GlShader, shader, name, ThingShader); say(shader->shader ? shader->shader->problem : NULL, room, length, text); }
void glGetShaderSource(GLuint name, GLsizei room, GLsizei *length, GLchar *text) { SELF(); NEED(const GlShader, shader, name, ThingShader); say(shader->source, room, length, text); }
void glGetShaderPrecisionFormat(GLenum shaderType, GLenum precisionType, GLint *range, GLint *precision) { (void)shaderType; int isWhole = precisionType >= GL_LOW_INT; range[0] = isWhole ? 31 : 127; range[1] = isWhole ? 30 : 127; *precision = isWhole ? 0 : 23; }
void glReleaseShaderCompiler(void) {}

GLuint glCreateProgram(void) { SELF(0); return makeNamed(ThingProgram, 0); }
void glDeleteProgram(GLuint program) { SELF(); endNamed(program, ThingProgram); endUnneeded(); }
GLboolean glIsProgram(GLuint program) { SELF(0); return thingNamed(program, ThingProgram) != NULL; }
void glAttachShader(GLuint name, GLuint shaderName) {
    SELF();
    NEED(GlProgram, program, name, ThingProgram);
    NEED(GlShader, shader, shaderName, ThingShader);
    GlShader **place = &program->attached[shader->type == GL_FRAGMENT_SHADER];
    if (*place) FAIL(GL_INVALID_OPERATION);
    *place = shader;
}
void glDetachShader(GLuint name, GLuint shaderName) {
    SELF();
    NEED(GlProgram, program, name, ThingProgram);
    NEED(GlShader, shader, shaderName, ThingShader);
    GlShader **place = &program->attached[shader->type == GL_FRAGMENT_SHADER];
    if (*place != shader) FAIL(GL_INVALID_OPERATION);
    *place = NULL;
    endUnneeded();
}
void glGetAttachedShaders(GLuint name, GLsizei most, GLsizei *count, GLuint *shaders) {
    SELF();
    NEED(const GlProgram, program, name, ThingProgram);
    GLsizei have = 0;
    for (int side = 0; side < 2; side++) if (program->attached[side] && have < most) shaders[have++] = nameOfThing(program->attached[side]);
    if (count) *count = have;
}
void glBindAttribLocation(GLuint name, GLuint index, const GLchar *attribute) {
    SELF();
    NEED(GlProgram, program, name, ThingProgram);
    if (index >= ATTRIBUTES) FAIL(GL_INVALID_VALUE);
    Binding *binding = takeFromPool(&program->pool, sizeof *binding);
    *binding = (Binding){ copyToPool(&program->pool, attribute, strlen(attribute)), (int)index, program->bindings };
    program->bindings = binding;
}
void glLinkProgram(GLuint name) { SELF(); NEED(GlProgram, program, name, ThingProgram); if (isCaptured(gl, program)) FAIL(GL_INVALID_OPERATION); linkGl(gl, program); }
void glValidateProgram(GLuint name) { SELF(); NEED(const GlProgram, program, name, ThingProgram); (void)program; }
static void play_glUseProgram(const Word *words) { glUseProgram((GLuint)words[0].u); }
void glUseProgram(GLuint name) {
    SELF();
    NOTE(play_glUseProgram, { .u = name });
    GlProgram *program = thingNamed(name, ThingProgram);
    if (name && !program) FAIL(GL_INVALID_VALUE);
    if ((program && !program->isLinked) || (gl->transform->isActive && !gl->transform->isPaused)) FAIL(GL_INVALID_OPERATION);
    gl->program = program;
    endUnneeded();
}
void glGetProgramiv(GLuint name, GLenum what, GLint *value) {
    SELF();
    NEED(const GlProgram, program, name, ThingProgram);
    GLint most = 0;
    #define LONGEST(count, name_, more) for (int index = 0; index < (count); index++) { GLint own = lengthOf(name_) + (more); if (own > most) most = own; } *value = most; break
    switch (what) {
    case GL_LINK_STATUS: case GL_VALIDATE_STATUS: *value = program->isLinked; break;
    case GL_DELETE_STATUS: *value = program->thing.isGone; break;
    case GL_INFO_LOG_LENGTH: *value = lengthOf(program->problem); break;
    case GL_ATTACHED_SHADERS: *value = (program->attached[0] != NULL) + (program->attached[1] != NULL); break;
    case GL_ACTIVE_UNIFORMS: *value = program->uniformCount; break;
    case GL_ACTIVE_ATTRIBUTES: *value = program->inputCount; break;
    case GL_ACTIVE_UNIFORM_BLOCKS: *value = program->blockCount; break;
    case GL_TRANSFORM_FEEDBACK_VARYINGS: *value = program->captureCount; break;
    case GL_TRANSFORM_FEEDBACK_BUFFER_MODE: *value = program->isApart ? GL_SEPARATE_ATTRIBS : GL_INTERLEAVED_ATTRIBS; break;
    case GL_COMPUTE_WORK_GROUP_SIZE: if (!program->isLinked || !program->shaders[0]->isCompute) FAIL(GL_INVALID_OPERATION); for (int axis = 0; axis < 3; axis++) value[axis] = program->shaders[0]->groupSize[axis]; break;
    case GL_ACTIVE_UNIFORM_MAX_LENGTH: LONGEST(program->uniformCount, program->uniformList[index].name, 3 * fieldOf(&program->uniformList[index])->isArray);
    case GL_ACTIVE_ATTRIBUTE_MAX_LENGTH: LONGEST(program->inputCount, program->inputs[index].name, 0);
    case GL_ACTIVE_UNIFORM_BLOCK_MAX_NAME_LENGTH: LONGEST(program->blockCount, program->blocks[index].name, 0);
    case GL_TRANSFORM_FEEDBACK_VARYING_MAX_LENGTH: LONGEST(program->captureCount, program->captures[index].name, 0);
    default: FAIL(GL_INVALID_ENUM);
    }
}
void glGetProgramInfoLog(GLuint name, GLsizei room, GLsizei *length, GLchar *text) { SELF(); NEED(const GlProgram, program, name, ThingProgram); say(program->problem, room, length, text); }

// The program, if it is linked; NULL: it is not, and that is said.
static GlProgram *linkedProgram(Gl *gl, GLuint name) {
    GlProgram *program = thingNamed(name, ThingProgram);
    if (!program || !program->isLinked) { glFail(gl, program ? GL_INVALID_OPERATION : GL_INVALID_VALUE); return NULL; }
    return program;
}
GLint glGetAttribLocation(GLuint name, const GLchar *attribute) {
    SELF(-1);
    const GlProgram *program = linkedProgram(gl, name);
    for (int index = 0; program && index < program->inputCount; index++) if (strcmp(program->inputs[index].name, attribute) == 0) return program->inputs[index].location;
    return -1;
}
GLint glGetFragDataLocation(GLuint name, const GLchar *output) {
    SELF(-1);
    const GlProgram *program = linkedProgram(gl, name);
    size_t length = strcspn(output, "[");
    int element = output[length] ? atoi(output + length + 1) : 0;
    if (program) for (const ShaderField *field = program->shaders[1]->outputs; field; field = field->next) if (strncmp(field->name, output, length) == 0 && !field->name[length] && element >= 0 && element < field->count && (!output[length] || field->isArray)) return field->slot / 4 + element;
    return -1;
}

static void sayUniform(const GlUniform *uniform, GLsizei room, GLsizei *length, GLchar *name) {
    char whole[420];
    snprintf(whole, sizeof whole, "%.400s%s", uniform->name, fieldOf(uniform)->isArray ? "[0]" : "");
    say(whole, room, length, name);
}
void glGetActiveAttrib(GLuint programName, GLuint index, GLsizei room, GLsizei *length, GLint *size, GLenum *type, GLchar *name) {
    SELF();
    NEED(const GlProgram, program, programName, ThingProgram);
    if (index >= (GLuint)program->inputCount) FAIL(GL_INVALID_VALUE);
    *size = 1;
    *type = (GLenum)program->inputs[index].type;
    say(program->inputs[index].name, room, length, name);
}
void glGetActiveUniform(GLuint programName, GLuint index, GLsizei room, GLsizei *length, GLint *size, GLenum *type, GLchar *name) {
    SELF();
    NEED(const GlProgram, program, programName, ThingProgram);
    if (index >= (GLuint)program->uniformCount) FAIL(GL_INVALID_VALUE);
    *size = program->uniformList[index].count;
    *type = (GLenum)program->uniformList[index].type;
    sayUniform(&program->uniformList[index], room, length, name);
}
void glGetActiveUniformsiv(GLuint name, GLsizei count, const GLuint *indices, GLenum what, GLint *values) {
    SELF();
    NEED(const GlProgram, program, name, ThingProgram);
    for (GLsizei index = 0; index < count; index++) if (indices[index] >= (GLuint)program->uniformCount) FAIL(GL_INVALID_VALUE);
    for (GLsizei index = 0; index < count; index++) {
        const GlUniform *uniform = &program->uniformList[indices[index]];
        const ShaderField *field = fieldOf(uniform);
        int isInBlock = field->block >= 0;
        switch (what) {
        case GL_UNIFORM_TYPE: values[index] = uniform->type; break;
        case GL_UNIFORM_SIZE: values[index] = uniform->count; break;
        case GL_UNIFORM_NAME_LENGTH: values[index] = lengthOf(uniform->name) + 3 * field->isArray; break;
        case GL_UNIFORM_BLOCK_INDEX: values[index] = -1; for (int one = 0; isInBlock && one < program->blockCount; one++) if (program->blocks[one].numbers[!uniform->fields[0]] == field->block) values[index] = one; break;
        case GL_UNIFORM_OFFSET: values[index] = isInBlock ? field->offset : -1; break;
        case GL_UNIFORM_ARRAY_STRIDE: values[index] = !isInBlock ? -1 : field->isArray ? field->stride : 0; break;
        case GL_UNIFORM_MATRIX_STRIDE: values[index] = !isInBlock ? -1 : field->columns > 1 ? 16 : 0; break;
        case GL_UNIFORM_IS_ROW_MAJOR: values[index] = field->isTurned; break;
        default: FAIL(GL_INVALID_ENUM);
        }
    }
}
void glGetUniformIndices(GLuint programName, GLsizei count, const GLchar *const *names, GLuint *indices) {
    SELF();
    NEED(const GlProgram, program, programName, ThingProgram);
    for (GLsizei index = 0; index < count; index++) {
        const char *name = names[index];
        size_t length = strlen(name);
        if (length > 3 && strcmp(name + length - 3, "[0]") == 0) length -= 3;
        indices[index] = GL_INVALID_INDEX;
        for (int one = 0; one < program->uniformCount; one++) if (strncmp(program->uniformList[one].name, name, length) == 0 && !program->uniformList[one].name[length] && (!name[length] || fieldOf(&program->uniformList[one])->isArray)) indices[index] = (GLuint)one;
    }
}

#define LOCATION_BITS 12            // of a location: which one of a list. So the next one of it has the next location. What a program says itself is below all of those
GLint glGetUniformLocation(GLuint programName, const GLchar *name) {
    SELF(-1);
    const GlProgram *program = linkedProgram(gl, programName);
    int element, found = program ? findUniform(program, name, &element) : -1;
    return found < 0 || element >= 1 << LOCATION_BITS ? -1 : program->uniformList[found].location >= 0 ? program->uniformList[found].location + element : (found + 1) << LOCATION_BITS | element;
}
static GlPlace placeAt(GlProgram *program, GLint location) {
    if (location >= 0 && location < 1 << LOCATION_BITS) for (int index = 0; index < program->uniformCount; index++) {
        const GlUniform *uniform = &program->uniformList[index];
        if (uniform->location >= 0 && location >= uniform->location && location < uniform->location + uniform->count) return (GlPlace){ .program = program, .uniform = index, .element = location - uniform->location };
    }
    return (GlPlace){ .program = program, .uniform = (location >> LOCATION_BITS) - 1, .element = location & ((1 << LOCATION_BITS) - 1) };
}
static int isPlace(const GlPlace *place) { return place->uniform >= 0 && place->uniform < place->program->uniformCount && fieldOf(&place->program->uniformList[place->uniform])->block < 0 && place->element < place->program->uniformList[place->uniform].count; }
static void playSetAt(const Word *words);
static void setAt(GLint location, GLsizei count, const void *values, int size, enum BasicKind kind) {
    SELF();
    if (location == -1) return;
    if (count < 0) FAIL(GL_INVALID_VALUE);
    if (gl->isDesktop && count && count <= 1024) {
        Word *own = malloc((size_t)(4 + count * size) * sizeof *own);
        if (!own) FAIL(GL_OUT_OF_MEMORY);
        own[0].i = location; own[1].i = count; own[2].i = size; own[3].i = (int)kind;
        memcpy(own + 4, values, (size_t)(count * size) * sizeof *own);
        int isAll = noteCall(playSetAt, own, 4 + count * size);
        free(own);
        if (isAll) return;
    }
    if (!gl->program) FAIL(GL_INVALID_OPERATION);
    GlPlace place = placeAt(gl->program, location);
    if (!isPlace(&place) || (count > 1 && !fieldOf(&gl->program->uniformList[place.uniform])->isArray)) FAIL(GL_INVALID_OPERATION);
    if (count) setUniform(gl, &place, values, count > (1 << 24) / size ? 0 : count * size, size, kind);
}
static void playSetAt(const Word *words) { setAt(words[0].i, words[1].i, words + 4, words[2].i, (enum BasicKind)words[3].i); }
#define UNIFORM(ending, type, kind) \
    void glUniform1##ending(GLint location, type x) { setAt(location, 1, &x, 1, kind); } \
    void glUniform2##ending(GLint location, type x, type y) { const type all[2] = { x, y }; setAt(location, 1, all, 2, kind); } \
    void glUniform3##ending(GLint location, type x, type y, type z) { const type all[3] = { x, y, z }; setAt(location, 1, all, 3, kind); } \
    void glUniform4##ending(GLint location, type x, type y, type z, type w) { const type all[4] = { x, y, z, w }; setAt(location, 1, all, 4, kind); } \
    void glUniform1##ending##v(GLint location, GLsizei count, const type *values) { setAt(location, count, values, 1, kind); } \
    void glUniform2##ending##v(GLint location, GLsizei count, const type *values) { setAt(location, count, values, 2, kind); } \
    void glUniform3##ending##v(GLint location, GLsizei count, const type *values) { setAt(location, count, values, 3, kind); } \
    void glUniform4##ending##v(GLint location, GLsizei count, const type *values) { setAt(location, count, values, 4, kind); }
UNIFORM(f, GLfloat, KindFloat)
UNIFORM(i, GLint, KindWhole)
UNIFORM(ui, GLuint, KindUnsigned)
static void setMatrices(GLint location, GLsizei count, int isTurned, const GLfloat *values, int columns, int rows) {
    int size = columns * rows;
    if (!isTurned) { setAt(location, count, values, size, KindFloat); return; }
    if (location == -1) return;
    float *turned = malloc((size_t)(count > 0 ? count : 0) * (size_t)size * sizeof(float) + 1);
    if (!turned) { if (core) glFail(core->gl, GL_OUT_OF_MEMORY); return; }
    for (int index = 0; index < count; index++) for (int column = 0; column < columns; column++) for (int row = 0; row < rows; row++) turned[index * size + column * rows + row] = values[index * size + row * columns + column];
    setAt(location, count, turned, size, KindFloat);
    free(turned);
}
#define MATRIX(name, columns, rows) void glUniformMatrix##name##fv(GLint location, GLsizei count, GLboolean transpose, const GLfloat *values) { setMatrices(location, count, transpose, values, columns, rows); }
MATRIX(2, 2, 2) MATRIX(3, 3, 3) MATRIX(4, 4, 4) MATRIX(2x3, 2, 3) MATRIX(3x2, 3, 2) MATRIX(2x4, 2, 4) MATRIX(4x2, 4, 2) MATRIX(3x4, 3, 4) MATRIX(4x3, 4, 3)

static int uniformAt(Gl *gl, GLuint name, GLint location, double *to) { // how many numbers; 0: it is a mistake, and said
    GlProgram *program = linkedProgram(gl, name);
    if (!program) return 0;
    GlPlace place = placeAt(program, location);
    if (location < 0 || !isPlace(&place)) { glFail(gl, GL_INVALID_OPERATION); return 0; }
    const GlUniform *uniform = &program->uniformList[place.uniform];
    int side = !uniform->fields[0];
    const Word *from = program->uniforms[side] + uniform->fields[side]->slot + place.element * uniform->words;
    enum BasicKind kind = uniform->fields[side]->kind;
    for (int index = 0; index < uniform->words; index++) to[index] = kind == KindFloat ? (double)from[index].f : kind == KindTruth ? from[index].u != 0 : kind == KindUnsigned ? (double)from[index].u : (double)from[index].i;
    return uniform->words;
}
#define UNIFORM_IS(ending, type, change) void glGetUniform##ending##v(GLuint program, GLint location, type *values) { SELF(); double own[16]; int count = uniformAt(gl, program, location, own); for (int index = 0; index < count; index++) { double value = own[index]; values[index] = (type)(change); } }
UNIFORM_IS(f, GLfloat, value)
UNIFORM_IS(i, GLint, (int64_t)value)
UNIFORM_IS(ui, GLuint, (int64_t)value)

GLuint glGetUniformBlockIndex(GLuint programName, const GLchar *name) {
    SELF(GL_INVALID_INDEX);
    const GlProgram *program = linkedProgram(gl, programName);
    for (int index = 0; program && index < program->blockCount; index++) if (strcmp(program->blocks[index].name, name) == 0) return (GLuint)index;
    return GL_INVALID_INDEX;
}
#define BLOCK(changes) SELF(); NEED(changes GlProgram, program, name, ThingProgram); if (index >= (GLuint)program->blockCount) FAIL(GL_INVALID_VALUE); changes GlBlock *block = &program->blocks[index]
void glUniformBlockBinding(GLuint name, GLuint index, GLuint binding) { BLOCK(); if (binding >= UNIFORM_BINDINGS) FAIL(GL_INVALID_VALUE); block->binding = (int)binding; }
void glGetActiveUniformBlockName(GLuint name, GLuint index, GLsizei room, GLsizei *length, GLchar *text) { BLOCK(const); say(block->name, room, length, text); }
void glGetActiveUniformBlockiv(GLuint name, GLuint index, GLenum what, GLint *values) {
    BLOCK(const);
    int count = 0;
    switch (what) {
    case GL_UNIFORM_BLOCK_BINDING: *values = block->binding; break;
    case GL_UNIFORM_BLOCK_DATA_SIZE: *values = block->size; break;
    case GL_UNIFORM_BLOCK_NAME_LENGTH: *values = lengthOf(block->name); break;
    case GL_UNIFORM_BLOCK_REFERENCED_BY_VERTEX_SHADER: *values = block->isUsed[0]; break;
    case GL_UNIFORM_BLOCK_REFERENCED_BY_FRAGMENT_SHADER: *values = block->isUsed[1]; break;
    case GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS: case GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES:
        for (int one = 0; one < program->uniformCount; one++) for (int side = 0; side < 2; side++) {
            const ShaderField *field = program->uniformList[one].fields[side];
            if (!field || field->block < 0 || field->block != block->firsts[side]) continue;
            if (what == GL_UNIFORM_BLOCK_ACTIVE_UNIFORM_INDICES) values[count] = one;
            count++;
            break;
        }
        if (what == GL_UNIFORM_BLOCK_ACTIVE_UNIFORMS) *values = count;
        break;
    default: FAIL(GL_INVALID_ENUM);
    }
}

// MARK: - Textures

static void play_glActiveTexture(const Word *words) { glActiveTexture((GLenum)words[0].u); }
void glActiveTexture(GLenum unit) { SELF(); NOTE(play_glActiveTexture, { .u = unit }); if (unit < GL_TEXTURE0 || unit >= GL_TEXTURE0 + UNITS) FAIL(GL_INVALID_ENUM); gl->unit = (int)(unit - GL_TEXTURE0); }
static void play_glBindTexture(const Word *words) { glBindTexture((GLenum)words[0].u, (GLuint)words[1].u); }
void glBindTexture(GLenum target, GLuint name) {
    SELF();
    NOTE(play_glBindTexture, { .u = target }, { .u = name });
    if (target != GL_TEXTURE_2D && target != GL_TEXTURE_3D && target != GL_TEXTURE_2D_ARRAY && target != GL_TEXTURE_CUBE_MAP) FAIL(GL_INVALID_ENUM);
    FIND_OR_MAKE(GlTexture, texture, name, ThingTexture);
    if (texture && texture->target && texture->target != (int)target) FAIL(GL_INVALID_OPERATION);
    if (texture) texture->target = (int)target;
    *textureFor(gl, (int)target) = texture;
    if (!texture) fillUnits(core);
}
void glBindSampler(GLuint unit, GLuint name) { SELF(); if (unit >= UNITS) FAIL(GL_INVALID_VALUE); FIND(GlSampler, sampler, name, ThingSampler); gl->units[unit].sampler = sampler; }

// The texture that is bound there; NULL: that is a mistake, and said.
static GlTexture *boundTexture(Gl *gl, GLenum target) {
    GlTexture **place = textureFor(gl, (int)target);
    if (place && *place) return *place;
    glFail(gl, place ? GL_INVALID_OPERATION : GL_INVALID_ENUM);
    return NULL;
}
static void change(Gl *gl, Looking *looking, GLenum name, double value) {
    if (gl->isDesktop && (value == 0x2900 || value == 0x812D) && (name == GL_TEXTURE_WRAP_S || name == GL_TEXTURE_WRAP_T || name == GL_TEXTURE_WRAP_R)) value = GL_CLAMP_TO_EDGE;     // GL_CLAMP and GL_CLAMP_TO_BORDER: there are no borders
    if (gl->isDesktop && (name == 0x1004 || name == 0x8066 || name == 0x8501 || name == 0x884B)) return;       // border color, priority, a bias, and how depths are seen
    if (looking && !changeLooking(looking, (int)name, value)) glFail(gl, GL_INVALID_ENUM);
}
#define GENERATE_MIPMAP 0x8191       // only on the desktop: smaller levels are made whenever the first one comes
static Looking *lookingAt(Gl *gl, GLenum target) { GlTexture *texture = boundTexture(gl, target); return texture ? &texture->looking : NULL; }
static Looking *lookingOf(Gl *gl, GLuint name) { GlSampler *sampler = thingNamed(name, ThingSampler); if (!sampler) glFail(gl, GL_INVALID_OPERATION); return sampler ? &sampler->looking : NULL; }
static void playChangeTexture(const Word *words);
static void changeTexture(GLenum target, GLenum name, double value) {
    SELF();
    NOTE(playChangeTexture, { .u = target }, { .u = name }, { .f = (float)value });
    if (gl->isDesktop && name == GENERATE_MIPMAP) { GlTexture *texture = boundTexture(gl, target); if (texture) texture->makesLevels = value != 0; return; }
    change(gl, lookingAt(gl, target), name, value);
}
static void playChangeTexture(const Word *words) { changeTexture(words[0].u, words[1].u, (double)words[2].f); }
void glTexParameterf(GLenum target, GLenum name, GLfloat value) { changeTexture(target, name, (double)value); }
void glTexParameteri(GLenum target, GLenum name, GLint value) { changeTexture(target, name, value); }
void glTexParameterfv(GLenum target, GLenum name, const GLfloat *value) { glTexParameterf(target, name, *value); }
void glTexParameteriv(GLenum target, GLenum name, const GLint *value) { glTexParameteri(target, name, *value); }
void glSamplerParameterf(GLuint sampler, GLenum name, GLfloat value) { SELF(); change(gl, lookingOf(gl, sampler), name, (double)value); }
void glSamplerParameteri(GLuint sampler, GLenum name, GLint value) { SELF(); change(gl, lookingOf(gl, sampler), name, value); }
void glSamplerParameterfv(GLuint sampler, GLenum name, const GLfloat *value) { glSamplerParameterf(sampler, name, *value); }
void glSamplerParameteriv(GLuint sampler, GLenum name, const GLint *value) { glSamplerParameteri(sampler, name, *value); }
static int looksHow(Gl *gl, const Looking *looking, const GlTexture *texture, GLenum name, double *to) { // 0: it is a mistake, and said
    if (!looking) return 0;
    switch (name) {
    case GL_TEXTURE_MAG_FILTER: ONE(looking->magnified);
    case GL_TEXTURE_MIN_FILTER: ONE(looking->minimum);
    case GL_TEXTURE_WRAP_S: ONE(looking->wrap[0]);
    case GL_TEXTURE_WRAP_T: ONE(looking->wrap[1]);
    case GL_TEXTURE_WRAP_R: ONE(looking->wrap[2]);
    case GL_TEXTURE_MIN_LOD: ONE(looking->leastLevel);
    case GL_TEXTURE_MAX_LOD: ONE(looking->mostLevel);
    case GL_TEXTURE_COMPARE_MODE: ONE(looking->compares ? GL_COMPARE_REF_TO_TEXTURE : 0);
    case GL_TEXTURE_COMPARE_FUNC: ONE(looking->compareFunction);
    }
    if (texture) switch (name) {
    case GL_TEXTURE_BASE_LEVEL: ONE(looking->base);
    case GL_TEXTURE_MAX_LEVEL: ONE(looking->most);
    case GL_TEXTURE_IMMUTABLE_FORMAT: ONE(texture->fixedLevels != 0);
    case GL_TEXTURE_IMMUTABLE_LEVELS: ONE(texture->fixedLevels);
    }
    glFail(gl, GL_INVALID_ENUM);
    return 0;
}
#define LOOKS(ending, type) \
    void glGetTexParameter##ending##v(GLenum target, GLenum name, type *value) { SELF(); double own; const GlTexture *texture = boundTexture(gl, target); if (texture && looksHow(gl, &texture->looking, texture, name, &own)) *value = (type)own; } \
    void glGetSamplerParameter##ending##v(GLuint sampler, GLenum name, type *value) { SELF(); double own; if (looksHow(gl, lookingOf(gl, sampler), NULL, name, &own)) *value = (type)own; }
LOOKS(i, GLint)
LOOKS(f, GLfloat)

// Where pixels come from, or go to: the program's own memory, or a buffer that is bound for that. 0: it is a mistake, and said.
static int findBytes(Gl *gl, GlBuffer *buffer, const void *pointer, uint8_t **bytes, size_t *length) {
    *bytes = (uint8_t *)(uintptr_t)pointer;
    *length = ANY_LENGTH;
    if (!buffer) return 1;
    size_t offset = (size_t)(uintptr_t)pointer;
    useBufferHere(buffer, 0);
    if (offset > buffer->length) { glFail(gl, GL_INVALID_OPERATION); return 0; }
    *bytes = buffer->bytes + offset;
    *length = buffer->length - offset;
    return 1;
}
static Plane *levelOf(GlTexture *texture, GLenum target, GLint level) { return &texture->levels[faceFor((int)target)][level]; }

// In the orders only desktop OpenGL knows, too.
static void readAnyTexels(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int depth, int format, int type, const uint8_t *bytes, size_t length) {
    if (!gl->isDesktop || !isOrdered(format, type)) { readTexels(gl, plane, x, y, z, width, height, depth, format, type, bytes, length); return; }
    uint8_t *plain = orderedPixels(gl, format, type, width, height, depth, bytes, length);
    if (!plain) { if (width && height && depth) glFail(gl, GL_INVALID_OPERATION); return; }
    int row = gl->unpackRow, high = gl->unpackHeight, skip[3] = { gl->unpackSkip[0], gl->unpackSkip[1], gl->unpackSkip[2] };
    gl->unpackRow = gl->unpackHeight = gl->unpackSkip[0] = gl->unpackSkip[1] = gl->unpackSkip[2] = 0;
    readTexels(gl, plane, x, y, z, width, height, depth, GL_RGBA, GL_UNSIGNED_BYTE, plain, (size_t)width * (size_t)height * (size_t)depth * 4);
    gl->unpackRow = row; gl->unpackHeight = high;
    memcpy(gl->unpackSkip, skip, sizeof skip);
    free(plain);
}

void glTexImage3D(GLenum target, GLint level, GLint inside, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLenum format, GLenum type, const void *pixels) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    uint8_t *bytes;
    size_t length;
    if (!texture || !findBytes(gl, gl->unpackBuffer, pixels, &bytes, &length)) return;
    if (target == GL_TEXTURE_CUBE_MAP) FAIL(GL_INVALID_ENUM);
    if (level < 0 || level >= LEVELS || border) FAIL(GL_INVALID_VALUE);
    if (texture->fixedLevels || packedExtension(inside)) FAIL(GL_INVALID_OPERATION);
    Plane *plane = levelOf(texture, target, level);
    if (gl->isDesktop) inside = insideFor(inside);
    if (makePlane(gl, plane, width, height, depth, 1, inside, isOrdered((int)format, (int)type) ? GL_UNSIGNED_BYTE : (int)type) && (gl->unpackBuffer || pixels)) readAnyTexels(gl, plane, 0, 0, 0, width, height, depth, (int)format, (int)type, bytes, length);
    if (texture->makesLevels && level == texture->looking.base) makeLevels(gl, texture);
}
void glTexImage2D(GLenum target, GLint level, GLint inside, GLsizei width, GLsizei height, GLint border, GLenum format, GLenum type, const void *pixels) { glTexImage3D(target, level, inside, width, height, 1, border, format, type, pixels); }
void glTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLenum type, const void *pixels) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    uint8_t *bytes;
    size_t length;
    if (!texture || !findBytes(gl, gl->unpackBuffer, pixels, &bytes, &length)) return;
    if (level < 0 || level >= LEVELS) FAIL(GL_INVALID_VALUE);
    Plane *plane = levelOf(texture, target, level);
    if (!plane->data || packedExtension(plane->format)) FAIL(GL_INVALID_OPERATION);
    useHere(plane, 1);
    readAnyTexels(gl, plane, x, y, z, width, height, depth, (int)format, (int)type, bytes, length);
    if (texture->makesLevels && level == texture->looking.base) makeLevels(gl, texture);
}
void glTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels) { glTexSubImage3D(target, level, x, y, 0, width, height, 1, format, type, pixels); }
void glTexStorage3D(GLenum target, GLsizei levels, GLenum inside, GLsizei width, GLsizei height, GLsizei depth) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    if (!texture) return;
    if (texture->fixedLevels) FAIL(GL_INVALID_OPERATION);
    if (levels < 1 || levels > LEVELS || width < 1 || height < 1 || depth < 1) FAIL(GL_INVALID_VALUE);
    for (int level = 0; level < levels; level++) {
        for (int face = 0; face < (target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) if (!makePlane(gl, &texture->levels[face][level], width, height, depth, 1, (int)inside, 0)) return;
        width = width > 1 ? width / 2 : 1; height = height > 1 ? height / 2 : 1;
        if (target == GL_TEXTURE_3D && depth > 1) depth /= 2;
    }
    texture->fixedLevels = levels;
    if (texture->looking.most > levels - 1) texture->looking.most = levels - 1;
}
void glTexStorage2D(GLenum target, GLsizei levels, GLenum inside, GLsizei width, GLsizei height) { glTexStorage3D(target, levels, inside, width, height, 1); }

void glCompressedTexImage3D(GLenum target, GLint level, GLenum inside, GLsizei width, GLsizei height, GLsizei depth, GLint border, GLsizei size, const void *data) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    uint8_t *bytes;
    size_t length;
    if (!texture || !findBytes(gl, gl->unpackBuffer, data, &bytes, &length)) return;
    if (target == GL_TEXTURE_CUBE_MAP || !packedExtension((int)inside)) FAIL(GL_INVALID_ENUM);
    if (texture->fixedLevels || target == GL_TEXTURE_3D) FAIL(GL_INVALID_OPERATION);
    if (level < 0 || level >= LEVELS || width < 0 || height < 0 || depth < 0 || border || packedLength((int)inside, width, height, depth) != size) FAIL(GL_INVALID_VALUE);
    if ((size_t)size > length) FAIL(GL_INVALID_OPERATION);
    Plane *plane = levelOf(texture, target, level);
    if (makePlane(gl, plane, width, height, depth, 1, (int)inside, 0) && (gl->unpackBuffer || data)) readPacked(plane, 0, 0, 0, width, height, depth, bytes);
}
void glCompressedTexImage2D(GLenum target, GLint level, GLenum inside, GLsizei width, GLsizei height, GLint border, GLsizei size, const void *data) { glCompressedTexImage3D(target, level, inside, width, height, 1, border, size, data); }
void glCompressedTexSubImage3D(GLenum target, GLint level, GLint x, GLint y, GLint z, GLsizei width, GLsizei height, GLsizei depth, GLenum format, GLsizei size, const void *data) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    uint8_t *bytes;
    size_t length;
    if (!texture || !findBytes(gl, gl->unpackBuffer, data, &bytes, &length)) return;
    if (!packedExtension((int)format)) FAIL(GL_INVALID_ENUM);
    if (level < 0 || level >= LEVELS) FAIL(GL_INVALID_VALUE);
    Plane *plane = levelOf(texture, target, level);
    if (!plane->data || plane->format != (int)format) FAIL(GL_INVALID_OPERATION);
    if (x < 0 || y < 0 || z < 0 || width < 0 || height < 0 || depth < 0 || x > plane->width - width || y > plane->height - height || z > plane->depth - depth || packedLength((int)format, width, height, depth) != size) FAIL(GL_INVALID_VALUE);
    if (x % 4 || y % 4 || (width % 4 && x + width != plane->width) || (height % 4 && y + height != plane->height) || (size_t)size > length) FAIL(GL_INVALID_OPERATION);
    useHere(plane, 1);
    readPacked(plane, x, y, z, width, height, depth, bytes);
}
void glCompressedTexSubImage2D(GLenum target, GLint level, GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLsizei size, const void *data) { glCompressedTexSubImage3D(target, level, x, y, 0, width, height, 1, format, size, data); }

void glCopyTexSubImage3D(GLenum target, GLint level, GLint toX, GLint toY, GLint toZ, GLint x, GLint y, GLsizei width, GLsizei height) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    Plane *from;
    int layer;
    if (!texture) return;
    if (level < 0 || level >= LEVELS) FAIL(GL_INVALID_VALUE);
    if (!isComplete(gl->read)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    Plane *plane = levelOf(texture, target, level);
    if (!readPlane(gl, &from, &layer) || !plane->data || packedExtension(plane->format)) FAIL(GL_INVALID_OPERATION);
    copyPart(gl, plane, toZ, toX, toY, from, layer, x, y, width, height);
}
void glCopyTexSubImage2D(GLenum target, GLint level, GLint toX, GLint toY, GLint x, GLint y, GLsizei width, GLsizei height) { glCopyTexSubImage3D(target, level, toX, toY, 0, x, y, width, height); }
void glCopyTexImage2D(GLenum target, GLint level, GLenum inside, GLint x, GLint y, GLsizei width, GLsizei height, GLint border) {
    SELF();
    GlTexture *texture = boundTexture(gl, target);
    if (!texture) return;
    if (level < 0 || level >= LEVELS || border) FAIL(GL_INVALID_VALUE);
    if (texture->fixedLevels || packedExtension((int)inside)) FAIL(GL_INVALID_OPERATION);
    if (makePlane(gl, levelOf(texture, target, level), width, height, 1, 1, (int)inside, 0)) glCopyTexSubImage3D(target, level, 0, 0, 0, x, y, width, height);
}
void glGenerateMipmap(GLenum target) { SELF(); GlTexture *texture = boundTexture(gl, target); if (texture) makeLevels(gl, texture); }

// MARK: - Framebuffers

void glBindFramebuffer(GLenum target, GLuint name) {
    SELF();
    if (target != GL_FRAMEBUFFER && target != GL_DRAW_FRAMEBUFFER && target != GL_READ_FRAMEBUFFER) FAIL(GL_INVALID_ENUM);
    FIND(GlFramebuffer, framebuffer, name, ThingFramebuffer);
    if (target != GL_READ_FRAMEBUFFER) gl->drawn = framebuffer;
    if (target != GL_DRAW_FRAMEBUFFER) gl->read = framebuffer;
}
GLenum glCheckFramebufferStatus(GLenum target) { SELF(0); return isComplete(target == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn) ? GL_FRAMEBUFFER_COMPLETE : GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT; }
static void attach(GLenum target, GLenum where, Attachment attachment) {
    SELF();
    GlFramebuffer *framebuffer = target == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn;
    if (!framebuffer) FAIL(GL_INVALID_OPERATION);
    if (attachment.level < 0 || attachment.level >= LEVELS || attachment.layer < 0) FAIL(GL_INVALID_VALUE);
    if (where >= GL_COLOR_ATTACHMENT0 && where < GL_COLOR_ATTACHMENT0 + COLORS) framebuffer->colors[where - GL_COLOR_ATTACHMENT0] = attachment;
    else if (where == GL_DEPTH_ATTACHMENT) framebuffer->depth = attachment;
    else if (where == GL_STENCIL_ATTACHMENT) framebuffer->stencil = attachment;
    else if (where == GL_DEPTH_STENCIL_ATTACHMENT) framebuffer->depth = framebuffer->stencil = attachment;
    else FAIL(GL_INVALID_ENUM);
}
void glFramebufferTexture2D(GLenum target, GLenum attachment, GLenum textureTarget, GLuint name, GLint level) { SELF(); FIND(GlTexture, texture, name, ThingTexture); attach(target, attachment, (Attachment){ .texture = texture, .level = level, .face = faceFor((int)textureTarget) }); }
void glFramebufferTextureLayer(GLenum target, GLenum attachment, GLuint name, GLint level, GLint layer) { SELF(); FIND(GlTexture, texture, name, ThingTexture); attach(target, attachment, (Attachment){ .texture = texture, .level = level, .layer = layer }); }
void glFramebufferRenderbuffer(GLenum target, GLenum attachment, GLenum renderbufferTarget, GLuint name) { SELF(); if (renderbufferTarget != GL_RENDERBUFFER) FAIL(GL_INVALID_ENUM); FIND(GlRenderbuffer, buffer, name, ThingRenderbuffer); attach(target, attachment, (Attachment){ .buffer = buffer }); }
void glGetFramebufferAttachmentParameteriv(GLenum target, GLenum where, GLenum what, GLint *value) {
    SELF();
    const GlFramebuffer *framebuffer = target == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn;
    if (!framebuffer) FAIL(GL_INVALID_OPERATION);
    const Attachment *found = where >= GL_COLOR_ATTACHMENT0 && where < GL_COLOR_ATTACHMENT0 + COLORS ? &framebuffer->colors[where - GL_COLOR_ATTACHMENT0] : where == GL_STENCIL_ATTACHMENT ? &framebuffer->stencil : where == GL_DEPTH_ATTACHMENT || where == GL_DEPTH_STENCIL_ATTACHMENT ? &framebuffer->depth : NULL;
    if (!found) FAIL(GL_INVALID_ENUM);
    switch (what) {
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE: *value = found->texture ? GL_TEXTURE : found->buffer ? GL_RENDERBUFFER : GL_NONE; break;
    case GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME: *value = (GLint)nameOfThing(found->texture ? (const void *)found->texture : found->buffer); break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LEVEL: *value = found->level; break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_LAYER: *value = found->layer; break;
    case GL_FRAMEBUFFER_ATTACHMENT_TEXTURE_CUBE_MAP_FACE: *value = found->texture && found->texture->target == GL_TEXTURE_CUBE_MAP ? GL_TEXTURE_CUBE_MAP_POSITIVE_X + found->face : 0; break;
    default: FAIL(GL_INVALID_ENUM);
    }
}
void glBindRenderbuffer(GLenum target, GLuint name) { SELF(); if (target != GL_RENDERBUFFER) FAIL(GL_INVALID_ENUM); FIND(GlRenderbuffer, buffer, name, ThingRenderbuffer); gl->renderbuffer = buffer; }
void glRenderbufferStorageMultisample(GLenum target, GLsizei samples, GLenum inside, GLsizei width, GLsizei height) {
    SELF();
    if (target != GL_RENDERBUFFER || packedExtension((int)inside)) FAIL(GL_INVALID_ENUM);
    if (!gl->renderbuffer || samples > 4) FAIL(GL_INVALID_OPERATION);
    if (samples < 0) FAIL(GL_INVALID_VALUE);
    gl->renderbuffer->format = (int)inside;
    makePlane(gl, &gl->renderbuffer->plane, width, height, 1, samples > 1 ? 4 : 1, inside == GL_STENCIL_INDEX8 ? GL_DEPTH_STENCIL : (int)inside, 0);
}
void glRenderbufferStorage(GLenum target, GLenum inside, GLsizei width, GLsizei height) { glRenderbufferStorageMultisample(target, 0, inside, width, height); }
void glGetRenderbufferParameteriv(GLenum target, GLenum name, GLint *value) {
    SELF();
    const GlRenderbuffer *buffer = gl->renderbuffer;
    if (target != GL_RENDERBUFFER) FAIL(GL_INVALID_ENUM);
    if (!buffer) FAIL(GL_INVALID_OPERATION);
    switch (name) {
    case GL_RENDERBUFFER_WIDTH: *value = buffer->plane.width; break;
    case GL_RENDERBUFFER_HEIGHT: *value = buffer->plane.height; break;
    case GL_RENDERBUFFER_INTERNAL_FORMAT: *value = buffer->format; break;
    case GL_RENDERBUFFER_SAMPLES: *value = buffer->plane.samples > 1 ? buffer->plane.samples : 0; break;
    default: FAIL(GL_INVALID_ENUM);
    }
}
void glGetInternalformativ(GLenum target, GLenum inside, GLenum name, GLsizei room, GLint *values) { // which numbers of samples there may be
    SELF();
    Plane plane = { 0 };
    if (target != GL_RENDERBUFFER || !findFormat((int)inside, 0, &plane) || (name != GL_SAMPLES && name != GL_NUM_SAMPLE_COUNTS)) FAIL(GL_INVALID_ENUM);
    int has = plane.store != StoreWholes;
    if (room > 0 && (name == GL_NUM_SAMPLE_COUNTS || has)) values[0] = name == GL_NUM_SAMPLE_COUNTS ? has : 4;
}
void glDrawBuffers(GLsizei count, const GLenum *buffers) {
    SELF();
    if (count < 0 || count > COLORS) FAIL(GL_INVALID_VALUE);
    if (!gl->drawn) { if (count != 1 || (buffers[0] != GL_BACK && buffers[0] != GL_NONE)) FAIL(GL_INVALID_OPERATION); gl->ownDraw = buffers[0] == GL_BACK; return; }
    for (int index = 0; index < count; index++) if (buffers[index] != GL_NONE && (gl->isDesktop ? buffers[index] < GL_COLOR_ATTACHMENT0 || buffers[index] >= GL_COLOR_ATTACHMENT0 + COLORS : buffers[index] != GL_COLOR_ATTACHMENT0 + (GLenum)index)) FAIL(GL_INVALID_OPERATION);
    for (int index = 0; index < COLORS; index++) gl->drawn->draws[index] = index < count && buffers[index] != GL_NONE ? (int)(buffers[index] - GL_COLOR_ATTACHMENT0) : -1;
}
void glReadBuffer(GLenum buffer) {
    SELF();
    if (gl->isDesktop && !gl->read && buffer == GL_FRONT) buffer = GL_BACK;       // there is only one picture
    if (!gl->read) { if (buffer != GL_BACK && buffer != GL_NONE) FAIL(GL_INVALID_OPERATION); gl->ownRead = buffer == GL_BACK; return; }
    if (buffer != GL_NONE && (buffer < GL_COLOR_ATTACHMENT0 || buffer >= GL_COLOR_ATTACHMENT0 + COLORS)) FAIL(buffer == GL_BACK ? GL_INVALID_OPERATION : GL_INVALID_ENUM);
    gl->read->reads = buffer == GL_NONE ? -1 : (int)(buffer - GL_COLOR_ATTACHMENT0);
}
void glBlitFramebuffer(GLint fromLeft, GLint fromBottom, GLint fromRight, GLint fromTop, GLint left, GLint bottom, GLint right, GLint top, GLbitfield mask, GLenum filter) { SELF(); blitGl(gl, (int[]){ fromLeft, fromBottom, fromRight, fromTop }, (int[]){ left, bottom, right, top }, (int)mask, filter == GL_LINEAR); }
void glInvalidateFramebuffer(GLenum target, GLsizei count, const GLenum *attachments) { SELF(); for (GLsizei index = 0; index < count; index++) invalidateGl(gl, (int)target, (int)attachments[index]); }
void glInvalidateSubFramebuffer(GLenum target, GLsizei count, const GLenum *attachments, GLint x, GLint y, GLsizei width, GLsizei height) { (void)target; (void)count; (void)attachments; (void)x; (void)y; (void)width; (void)height; }
void glReadPixels(GLint x, GLint y, GLsizei width, GLsizei height, GLenum format, GLenum type, void *pixels) {
    SELF();
    uint8_t *bytes;
    size_t length;
    if (width < 0 || height < 0) FAIL(GL_INVALID_VALUE);
    if (!findBytes(gl, gl->packBuffer, pixels, &bytes, &length)) return;
    if (!isComplete(gl->read)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    if (gl->packBuffer) gl->packBuffer->isSent = 0;
    if (gl->isDesktop && isOrdered((int)format, (int)type)) {
        uint8_t *plain = calloc((size_t)width * (size_t)height + 1, 4);
        int align = gl->packAlignment, row = gl->packRow, skip[2] = { gl->packSkip[0], gl->packSkip[1] };
        if (!plain) FAIL(GL_OUT_OF_MEMORY);
        gl->packRow = gl->packSkip[0] = gl->packSkip[1] = 0;
        int isRight = writeTexels(gl, x, y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, plain, (size_t)width * (size_t)height * 4);
        gl->packAlignment = align; gl->packRow = row; gl->packSkip[0] = skip[0]; gl->packSkip[1] = skip[1];
        if (isRight) placeOrdered(gl, (int)format, (int)type, width, height, plain, bytes);
        free(plain);
        return;
    }
    writeTexels(gl, x, y, width, height, (int)format, (int)type, bytes, length);
}

// MARK: - Drawing

static void play_glClear(const Word *words) { glClear((GLbitfield)words[0].u); }
void glClear(GLbitfield mask) { SELF(); NOTE(play_glClear, { .u = mask }); clearGl(gl, (int)mask); }
static void clearBuffer(GLenum buffer, GLint which, const void *values) {
    SELF();
    Word words[4] = { { 0 } };
    if (!isComplete(gl->drawn)) FAIL(GL_INVALID_FRAMEBUFFER_OPERATION);
    if (buffer != GL_COLOR && which) FAIL(GL_INVALID_VALUE);
    if (buffer == GL_COLOR) { if (which < 0 || which >= COLORS) FAIL(GL_INVALID_VALUE); memcpy(words, values, sizeof words); clearOne(gl, which, words, 0, 0, 1); return; }
    memcpy(words, values, 4);
    if (buffer == GL_DEPTH) clearOne(gl, 0, NULL, mostOf(0, leastOf(1, words[0].f)), 0, 2); else clearOne(gl, 0, NULL, 0, words[0].i, 4);
}
void glClearBufferfv(GLenum buffer, GLint which, const GLfloat *values) { SELF(); if (buffer != GL_COLOR && buffer != GL_DEPTH) FAIL(GL_INVALID_ENUM); clearBuffer(buffer, which, values); }
void glClearBufferiv(GLenum buffer, GLint which, const GLint *values) { SELF(); if (buffer != GL_COLOR && buffer != GL_STENCIL) FAIL(GL_INVALID_ENUM); clearBuffer(buffer, which, values); }
void glClearBufferuiv(GLenum buffer, GLint which, const GLuint *values) { SELF(); if (buffer != GL_COLOR) FAIL(GL_INVALID_ENUM); clearBuffer(buffer, which, values); }
void glClearBufferfi(GLenum buffer, GLint which, GLfloat depth, GLint stencil) { SELF(); if (buffer != GL_DEPTH_STENCIL) FAIL(GL_INVALID_ENUM); clearBuffer(GL_DEPTH, which, &depth); clearBuffer(GL_STENCIL, which, &stencil); }
void glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei copies) { SELF(); drawSpace((int)mode, first, count, 0, NULL, copies, 0); }
void glDrawArrays(GLenum mode, GLint first, GLsizei count) { glDrawArraysInstanced(mode, first, count, 1); }
void glDrawElementsInstanced(GLenum mode, GLsizei count, GLenum type, const void *indices, GLsizei copies) { SELF(); if (!type) FAIL(GL_INVALID_ENUM); drawSpace((int)mode, 0, count, (int)type, indices, copies, 0); }
void glDrawElements(GLenum mode, GLsizei count, GLenum type, const void *indices) { glDrawElementsInstanced(mode, count, type, indices, 1); }
void glDrawRangeElements(GLenum mode, GLuint start, GLuint end, GLsizei count, GLenum type, const void *indices) { SELF(); if (end < start) FAIL(GL_INVALID_VALUE); glDrawElementsInstanced(mode, count, type, indices, 1); }

// MARK: - Calculating

void glDispatchCompute(GLuint across, GLuint down, GLuint deep) { SELF(); computeGl(gl, (uint32_t[]){ across, down, deep }); }
void glDispatchComputeIndirect(GLintptr offset) {
    SELF();
    uint32_t counts[3];
    if (offset < 0 || offset % 4) FAIL(GL_INVALID_VALUE);
    if (!gl->indirectBuffer || gl->indirectBuffer->length < sizeof counts || (size_t)offset > gl->indirectBuffer->length - sizeof counts) FAIL(GL_INVALID_OPERATION);
    useBufferHere(gl->indirectBuffer, 0);
    memcpy(counts, gl->indirectBuffer->bytes + offset, sizeof counts);
    computeGl(gl, counts);
}
void glBindImageTexture(GLuint unit, GLuint name, GLint level, GLboolean isLayered, GLint layer, GLenum access, GLenum format) {
    SELF();
    static const GLenum formats[] = { GL_RGBA32F, GL_RGBA16F, GL_R32F, GL_RGBA8, GL_RGBA8_SNORM, GL_RGBA32I, GL_RGBA16I, GL_RGBA8I, GL_R32I, GL_RGBA32UI, GL_RGBA16UI, GL_RGBA8UI, GL_R32UI };
    GlTexture *texture = thingNamed(name, ThingTexture);
    int isKnown = 0;
    for (size_t index = 0; index < sizeof formats / sizeof formats[0]; index++) isKnown |= formats[index] == format;
    if (access != GL_READ_ONLY && access != GL_WRITE_ONLY && access != GL_READ_WRITE) FAIL(GL_INVALID_ENUM);
    if (unit >= IMAGE_UNITS || level < 0 || level >= LEVELS || layer < 0 || !isKnown || (name && !texture)) FAIL(GL_INVALID_VALUE);
    if (texture && !texture->fixedLevels) FAIL(GL_INVALID_OPERATION);
    if (texture) texture->isImage = 1;
    gl->images[unit] = (GlImage){ texture, level, isLayered != 0, layer, (int)access, (int)format };
}
// Each piece of work begins when what was before it has ended, so nothing has to wait.
void glMemoryBarrier(GLbitfield barriers) { (void)barriers; }
void glMemoryBarrierByRegion(GLbitfield barriers) { (void)barriers; }

// MARK: - Queries, transform feedback, fences

static GlQuery **queryFor(Gl *gl, GLenum target) { return target == GL_ANY_SAMPLES_PASSED || target == GL_ANY_SAMPLES_PASSED_CONSERVATIVE ? &gl->query : target == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN ? &gl->countsWritten : NULL; }
void glBeginQuery(GLenum target, GLuint name) {
    SELF();
    GlQuery **place = queryFor(gl, target), *query = thingNamed(name, ThingQuery);
    if (!place) FAIL(GL_INVALID_ENUM);
    if (!query || *place || (query->target && query->target != (int)target)) FAIL(GL_INVALID_OPERATION);
    query->target = (int)target;
    query->passed = 0;
    forgetCountOnCard(query);
    *place = query;
}
void glEndQuery(GLenum target) { SELF(); GlQuery **place = queryFor(gl, target); if (!place) FAIL(GL_INVALID_ENUM); if (!*place || (*place)->target != (int)target) FAIL(GL_INVALID_OPERATION); *place = NULL; }
void glGetQueryiv(GLenum target, GLenum name, GLint *value) { SELF(); GlQuery **place = queryFor(gl, target); if (!place || name != GL_CURRENT_QUERY) FAIL(GL_INVALID_ENUM); *value = *place && (*place)->target == (int)target ? (GLint)nameOfThing(*place) : 0; }
void glGetQueryObjectuiv(GLuint name, GLenum what, GLuint *value) {
    SELF();
    GlQuery *query = thingNamed(name, ThingQuery);
    if (!query || !query->target || query == gl->query || query == gl->countsWritten) FAIL(GL_INVALID_OPERATION);
    if (what != GL_QUERY_RESULT && what != GL_QUERY_RESULT_AVAILABLE) FAIL(GL_INVALID_ENUM);
    *value = what == GL_QUERY_RESULT_AVAILABLE ? 1 : query->target == GL_TRANSFORM_FEEDBACK_PRIMITIVES_WRITTEN ? query->passed : (GLuint)isPassed(gl, query);
}

void glBindTransformFeedback(GLenum target, GLuint name) {
    SELF();
    if (target != GL_TRANSFORM_FEEDBACK) FAIL(GL_INVALID_ENUM);
    if (gl->transform->isActive && !gl->transform->isPaused) FAIL(GL_INVALID_OPERATION);
    FIND(GlTransform, transform, name, ThingTransform);
    gl->transform = transform ? transform : gl->ownTransform;
}
void glTransformFeedbackVaryings(GLuint name, GLsizei count, const GLchar *const *names, GLenum mode) {
    SELF();
    NEED(GlProgram, program, name, ThingProgram);
    if (mode != GL_INTERLEAVED_ATTRIBS && mode != GL_SEPARATE_ATTRIBS) FAIL(GL_INVALID_ENUM);
    if (count < 0 || count > (mode == GL_SEPARATE_ATTRIBS ? CAPTURES : CAPTURED_WORDS)) FAIL(GL_INVALID_VALUE);
    program->wanted = takeFromPool(&program->pool, ((size_t)count + 1) * sizeof *program->wanted);
    for (GLsizei index = 0; index < count; index++) program->wanted[index] = copyToPool(&program->pool, names[index], strlen(names[index]));
    program->wantedCount = count;
    program->wantsApart = mode == GL_SEPARATE_ATTRIBS;
}
void glGetTransformFeedbackVarying(GLuint programName, GLuint index, GLsizei room, GLsizei *length, GLsizei *size, GLenum *type, GLchar *name) {
    SELF();
    NEED(const GlProgram, program, programName, ThingProgram);
    if (index >= (GLuint)program->captureCount) FAIL(GL_INVALID_VALUE);
    *size = program->captures[index].count;
    *type = (GLenum)program->captures[index].type;
    say(program->captures[index].name, room, length, name);
}
void glBeginTransformFeedback(GLenum mode) {
    SELF();
    GlTransform *transform = gl->transform;
    if (mode != GL_POINTS && mode != GL_LINES && mode != GL_TRIANGLES) FAIL(GL_INVALID_ENUM);
    if (transform->isActive || !gl->program || !gl->program->captureCount) FAIL(GL_INVALID_OPERATION);
    for (int part = 0; part < (gl->program->isApart ? gl->program->captureCount : 1); part++) if (!transform->parts[part].buffer) FAIL(GL_INVALID_OPERATION);
    transform->isActive = 1; transform->isPaused = 0; transform->mode = (int)mode; transform->cornerCount = 0; transform->program = gl->program;
}
void glEndTransformFeedback(void) { SELF(); if (!gl->transform->isActive) FAIL(GL_INVALID_OPERATION); gl->transform->isActive = gl->transform->isPaused = 0; endUnneeded(); }
void glPauseTransformFeedback(void) { SELF(); GlTransform *transform = gl->transform; if (!transform->isActive || transform->isPaused) FAIL(GL_INVALID_OPERATION); transform->isPaused = 1; }
void glResumeTransformFeedback(void) { SELF(); GlTransform *transform = gl->transform; if (!transform->isActive || !transform->isPaused || transform->program != gl->program) FAIL(GL_INVALID_OPERATION); transform->isPaused = 0; }

// What was asked for before is done as soon as anybody can see it, so a fence is always behind. It is the name of a thing.
GLsync glFenceSync(GLenum condition, GLbitfield flags) { SELF(NULL); if (condition != GL_SYNC_GPU_COMMANDS_COMPLETE || flags) { glFail(gl, flags ? GL_INVALID_VALUE : GL_INVALID_ENUM); return NULL; } return (GLsync)(uintptr_t)makeNamed(ThingSync, 0); }
GLboolean glIsSync(GLsync sync) { SELF(0); return thingNamed((GLuint)(uintptr_t)sync, ThingSync) != NULL; }
void glDeleteSync(GLsync sync) { SELF(); if (sync && !glIsSync(sync)) FAIL(GL_INVALID_VALUE); endNamed((GLuint)(uintptr_t)sync, ThingSync); }
GLenum glClientWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout) { SELF(GL_WAIT_FAILED); (void)flags; (void)timeout; if (glIsSync(sync)) return GL_ALREADY_SIGNALED; glFail(gl, GL_INVALID_VALUE); return GL_WAIT_FAILED; }
void glWaitSync(GLsync sync, GLbitfield flags, GLuint64 timeout) { SELF(); (void)flags; (void)timeout; if (!glIsSync(sync)) FAIL(GL_INVALID_VALUE); }
void glGetSynciv(GLsync sync, GLenum name, GLsizei room, GLsizei *length, GLint *values) {
    SELF();
    if (!glIsSync(sync)) FAIL(GL_INVALID_VALUE);
    if (name < GL_OBJECT_TYPE || name > GL_SYNC_FLAGS) FAIL(GL_INVALID_ENUM);
    if (room > 0) values[0] = name == GL_OBJECT_TYPE ? GL_SYNC_FENCE : name == GL_SYNC_CONDITION ? GL_SYNC_GPU_COMMANDS_COMPLETE : name == GL_SYNC_STATUS ? GL_SIGNALED : 0;
    if (length) *length = room > 0;
}
