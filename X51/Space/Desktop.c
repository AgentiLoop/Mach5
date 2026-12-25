// What desktop OpenGL has besides OpenGL ES (GL/gl.h). Whoever draws without a program of his own gets one that is written
// here for what is switched on, in the same language his would be in: so all that such programs find by themselves, as
// gl_ModelViewMatrix, is set in one place. Corners between glBegin and glEnd are gathered and drawn from a buffer, and shapes
// OpenGL ES does not have become triangles, or lines.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Desktop.h"
#include "GL/gl.h"
#include "GL/glu.h"

#define LIGHTS 8
#define STAGES 4                    // textures one after another, without a program
#define COORDINATES 8               // of textures, for each corner
#define PLANES 6
#define DEEPEST 32                  // of a stack
#define NESTED_LISTS 64
#define NAMES_MOST (1u << 20)
enum { PlaceSlot, NormalSlot = 2, ColorSlot, OtherColorSlot, FogSlot, TextureSlot = 8 };      // which attributes they are, as Shader.c says too

typedef struct { float m[16]; } Matrix;     // column by column
typedef struct { Matrix all[DEEPEST]; int top; } Stack;
typedef struct { float ambient[4], diffuse[4], specular[4], position[4], direction[3], exponent, cutoff, shares[3]; } Light;     // shares: how it gets less with the distance
typedef struct { float ambient[4], diffuse[4], specular[4], emission[4], shininess; } Material;
typedef struct { int isFlat, isDeep, isCube, how, makes, ways[4]; float color[4], object[4][4], eye[4][4]; } Stage;      // makes: which coordinates are calculated, a bit for each
typedef struct { // what glPushAttrib can keep
    int lights, isLit, isNormalized, isRescaled, followsColor, colorFace, colorPart, isTwoSided, isLocal, isStill;       // lights: a bit for each; isStill: flat shading
    float around[4];
    Light light[LIGHTS];
    Material material[2];
    int hasFog, fogKind;
    float fogColor[4], fogDensity, fogStart, fogEnd;
    int testsAlpha, alphaFunction;
    float alphaReference;
    int planes;
    float plane[PLANES][4];
    Stage stage[STAGES];
    int shapes[2];                  // how polygons are drawn, from both sides
    float pointSize;
    int matrixMode;
    GLuint listBase;
} Fixed;
typedef struct Kept { GLbitfield mask; Fixed fixed; Gl gl; } Kept;      // of gl only what is in the mask is looked at
typedef struct Made { struct Made *next; uint8_t key[80]; GlProgram *program; } Made;
typedef struct { Word *words; uint32_t count, room; int isMade; } List;

struct Desktop {
    Gl *gl;
    Fixed fixed;
    Stack models, projections, textures[COORDINATES];
    int clientStage;
    uint32_t state;                 // another number after everything that programs may see
    Made *made;
    int isBegun, mode;              // between glBegin and glEnd
    unsigned touched;               // which attributes were set since then
    float (*corners)[ATTRIBUTES][4];
    int cornerCount, cornerRoom;
    GlBuffer *corner, *element;     // what is drawn from
    size_t cornerBytes, elementBytes;
    int breaks;
    uint32_t breakIndex;
    List *lists;
    GLuint listCount;
    GLuint making;                  // which list; 0: none
    List fresh;                     // that, until it is done
    int isDoneToo, isPlaying;       // isDoneToo: GL_COMPILE_AND_EXECUTE
    Kept *kept[16];
    int keptCount;
};
static Desktop *desk;               // the one in use

#define SELF(nothing) Desktop *d = desk; if (!d || !d->gl->isDesktop) return nothing; Gl *gl = d->gl; (void)gl
#define FAIL(problem) do { glFail(gl, problem); return; } while (0)
#define CHANGED() (d->state++)

static const Matrix same = { { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 } };

Desktop *openDesktop(Gl *gl) {
    Desktop *d = calloc(1, sizeof *d);
    if (!d) return NULL;
    Fixed *fixed = &d->fixed;
    d->gl = gl;
    d->state = 1;
    d->corner = makeGlThing(gl, ThingBuffer, 0);
    d->element = makeGlThing(gl, ThingBuffer, 0);
    if (!d->corner || !d->element) { free(d); return NULL; }
    d->models.all[0] = d->projections.all[0] = same;
    for (int index = 0; index < COORDINATES; index++) d->textures[index].all[0] = same;
    for (int index = 0; index < LIGHTS; index++) {
        Light *light = &fixed->light[index];
        *light = (Light){ .ambient = { 0, 0, 0, 1 }, .diffuse = { 0, 0, 0, 1 }, .specular = { 0, 0, 0, 1 }, .position = { 0, 0, 1, 0 }, .direction = { 0, 0, -1 }, .cutoff = 180, .shares = { 1, 0, 0 } };
        for (int channel = 0; channel < 3 && !index; channel++) light->diffuse[channel] = light->specular[channel] = 1;
    }
    for (int side = 0; side < 2; side++) { fixed->material[side] = (Material){ { 0.2f, 0.2f, 0.2f, 1 }, { 0.8f, 0.8f, 0.8f, 1 }, { 0, 0, 0, 1 }, { 0, 0, 0, 1 }, 0 }; fixed->shapes[side] = GL_FILL; }
    for (int channel = 0; channel < 4; channel++) fixed->around[channel] = channel < 3 ? 0.2f : 1;
    for (int index = 0; index < STAGES; index++) {
        Stage *stage = &fixed->stage[index];
        stage->how = GL_MODULATE;
        for (int axis = 0; axis < 4; axis++) { stage->ways[axis] = GL_EYE_LINEAR; if (axis < 2) stage->object[axis][axis] = stage->eye[axis][axis] = 1; }
    }
    fixed->colorFace = GL_FRONT_AND_BACK; fixed->colorPart = GL_AMBIENT_AND_DIFFUSE;
    fixed->fogKind = GL_EXP; fixed->fogDensity = 1; fixed->fogEnd = 1;
    fixed->alphaFunction = GL_ALWAYS;
    fixed->pointSize = 1;
    fixed->matrixMode = GL_MODELVIEW;
    if (gl->isDesktop) { gl->fixed[NormalSlot][2].f = 1; for (int channel = 0; channel < 4; channel++) gl->fixed[ColorSlot][channel].f = 1; }
    return d;
}

void closeDesktop(Desktop *d) { // what it made in the context goes with that
    if (!d) return;
    if (desk == d) desk = NULL;
    for (Made *made = d->made, *next; made; made = next) { next = made->next; free(made); }
    for (GLuint name = 0; name < d->listCount; name++) free(d->lists[name].words);
    for (int index = 0; index < d->keptCount; index++) free(d->kept[index]);
    free(d->lists); free(d->fresh.words); free(d->corners); free(d);
}
void useDesktop(Desktop *desktop) { desk = desktop; }

// MARK: - Lists

typedef void Play(const Word *words);
#define HEAD ((int)(sizeof(Play *) / sizeof(Word)) + 1)     // which function, and how many words come for it

int noteCall(Play *play, const Word *words, int count) {
    Desktop *d = desk;
    if (!d || !d->making || d->isPlaying) return 0;
    List *list = &d->fresh;
    if (list->count + (uint32_t)(HEAD + count) > list->room) {
        uint32_t room = (list->room ? list->room * 2 : 256) + (uint32_t)count;
        Word *grown = realloc(list->words, room * sizeof *grown);
        if (!grown) { glFail(d->gl, GL_OUT_OF_MEMORY); return !d->isDoneToo; }
        list->words = grown;
        list->room = room;
    }
    memcpy(list->words + list->count, &play, sizeof play);
    list->words[list->count + (uint32_t)HEAD - 1].i = count;
    if (count) memcpy(list->words + list->count + HEAD, words, (size_t)count * sizeof *words);
    list->count += (uint32_t)(HEAD + count);
    return !d->isDoneToo;
}

static void playList(const Word *words) {
    Desktop *d = desk;
    GLuint name = words[0].u;
    if (name >= d->listCount || !d->lists[name].isMade || d->isPlaying >= NESTED_LISTS) return;
    d->isPlaying++;
    for (uint32_t at = 0; at < d->lists[name].count;) {
        const Word *own = d->lists[name].words + at;
        Play *play;
        memcpy(&play, own, sizeof play);
        play(own + HEAD);
        at += (uint32_t)(HEAD + own[HEAD - 1].i);
    }
    d->isPlaying--;
}

static int hasLists(Desktop *d, GLuint count) { // room for those with lower names
    if (count <= d->listCount) return 1;
    if (count > NAMES_MOST) return 0;
    GLuint room = count > d->listCount * 2 ? count : d->listCount * 2;
    List *grown = realloc(d->lists, room * sizeof *grown);
    if (!grown) return 0;
    memset(grown + d->listCount, 0, (room - d->listCount) * sizeof *grown);
    d->lists = grown;
    d->listCount = room;
    return 1;
}
GLuint glGenLists(GLsizei count) {
    SELF(0);
    if (count < 0) { glFail(gl, GL_INVALID_VALUE); return 0; }
    if (!count) return 0;
    GLuint first = 1, free_ = 0;
    for (GLuint name = 1; free_ < (GLuint)count; name++) if (name < d->listCount && d->lists[name].isMade) { free_ = 0; first = name + 1; } else free_++;
    if (!hasLists(d, first + (GLuint)count)) { glFail(gl, GL_OUT_OF_MEMORY); return 0; }
    for (GLuint name = first; name < first + (GLuint)count; name++) d->lists[name].isMade = 1;
    return first;
}
void glDeleteLists(GLuint name, GLsizei count) {
    SELF();
    if (count < 0) FAIL(GL_INVALID_VALUE);
    for (GLsizei index = 0; index < count && name + (GLuint)index < d->listCount; index++) { List *list = &d->lists[name + (GLuint)index]; free(list->words); *list = (List){ 0 }; }
}
GLboolean glIsList(GLuint name) { SELF(0); return name && name < d->listCount && d->lists[name].isMade; }
void glNewList(GLuint name, GLenum mode) {
    SELF();
    if (!name) FAIL(GL_INVALID_VALUE);
    if (mode != GL_COMPILE && mode != GL_COMPILE_AND_EXECUTE) FAIL(GL_INVALID_ENUM);
    if (d->making || d->isBegun) FAIL(GL_INVALID_OPERATION);
    if (!hasLists(d, name + 1)) FAIL(GL_OUT_OF_MEMORY);
    d->making = name;
    d->isDoneToo = mode == GL_COMPILE_AND_EXECUTE;
    d->fresh = (List){ 0 };
}
void glEndList(void) {
    SELF();
    if (!d->making) FAIL(GL_INVALID_OPERATION);
    List *list = &d->lists[d->making];
    free(list->words);
    *list = d->fresh;
    list->isMade = 1;
    d->fresh = (List){ 0 };
    d->making = 0;
}
void glCallList(GLuint name) { SELF(); const Word own = { .u = name }; NOTE(playList, own); playList(&own); }
void glListBase(GLuint base) { SELF(); d->fixed.listBase = base; }
void glCallLists(GLsizei count, GLenum type, const void *lists) {
    SELF();
    const uint8_t *bytes = lists;
    if (count < 0) FAIL(GL_INVALID_VALUE);
    for (GLsizei index = 0; index < count; index++) {
        GLint name;
        switch (type) {
        case GL_BYTE: name = ((const GLbyte *)lists)[index]; break;
        case GL_UNSIGNED_BYTE: name = bytes[index]; break;
        case GL_SHORT: name = ((const GLshort *)lists)[index]; break;
        case GL_UNSIGNED_SHORT: name = ((const GLushort *)lists)[index]; break;
        case GL_INT: case GL_UNSIGNED_INT: name = ((const GLint *)lists)[index]; break;
        case GL_FLOAT: name = (GLint)((const GLfloat *)lists)[index]; break;
        case GL_2_BYTES: name = bytes[index * 2] << 8 | bytes[index * 2 + 1]; break;
        case GL_3_BYTES: name = bytes[index * 3] << 16 | bytes[index * 3 + 1] << 8 | bytes[index * 3 + 2]; break;
        case GL_4_BYTES: name = (GLint)((uint32_t)bytes[index * 4] << 24 | (uint32_t)bytes[index * 4 + 1] << 16 | (uint32_t)bytes[index * 4 + 2] << 8 | bytes[index * 4 + 3]); break;
        default: FAIL(GL_INVALID_ENUM);
        }
        glCallList(d->fixed.listBase + (GLuint)name);
    }
}

// MARK: - Matrices

static Matrix product(const Matrix *a, const Matrix *b) {
    Matrix made;
    for (int column = 0; column < 4; column++) for (int row = 0; row < 4; row++) { float sum = 0; for (int index = 0; index < 4; index++) sum += a->m[index * 4 + row] * b->m[column * 4 + index]; made.m[column * 4 + row] = sum; }
    return made;
}
static int invert(const double from[16], double to[16]) { // 0: it cannot be
    double rows[4][8];
    for (int row = 0; row < 4; row++) for (int column = 0; column < 8; column++) rows[row][column] = column < 4 ? from[column * 4 + row] : column - 4 == row;
    for (int step = 0; step < 4; step++) {
        int best = step;
        for (int row = step + 1; row < 4; row++) if (fabs(rows[row][step]) > fabs(rows[best][step])) best = row;
        if (rows[best][step] == 0) return 0;
        for (int column = 0; column < 8; column++) { double swap = rows[step][column]; rows[step][column] = rows[best][column]; rows[best][column] = swap; }
        for (int column = 7; column >= step; column--) rows[step][column] /= rows[step][step];
        for (int row = 0; row < 4; row++) if (row != step) for (int column = 7; column >= step; column--) rows[row][column] -= rows[step][column] * rows[row][step];
    }
    for (int row = 0; row < 4; row++) for (int column = 0; column < 4; column++) to[column * 4 + row] = rows[row][column + 4];
    return 1;
}
static Matrix inverseOf(const Matrix *from) {
    double wide[16], made[16];
    Matrix result = same;
    for (int index = 0; index < 16; index++) wide[index] = (double)from->m[index];
    if (invert(wide, made)) for (int index = 0; index < 16; index++) result.m[index] = (float)made[index];
    return result;
}
static Matrix transposed(const Matrix *from) { Matrix made; for (int index = 0; index < 16; index++) made.m[index] = from->m[index % 4 * 4 + index / 4]; return made; }
static void transform(const Matrix *by, const float from[4], float to[4]) { float made[4]; for (int row = 0; row < 4; row++) made[row] = by->m[row] * from[0] + by->m[4 + row] * from[1] + by->m[8 + row] * from[2] + by->m[12 + row] * from[3]; memcpy(to, made, sizeof made); }

static Stack *stackOf(Desktop *d) { return d->fixed.matrixMode == GL_PROJECTION ? &d->projections : d->fixed.matrixMode == GL_TEXTURE ? &d->textures[d->gl->unit < COORDINATES ? d->gl->unit : 0] : &d->models; }
static int deepest(const Desktop *d, const Stack *stack) { return stack == &d->models ? DEEPEST : 4; }
static void playMode(const Word *words) { glMatrixMode(words[0].u); }
void glMatrixMode(GLenum mode) { SELF(); if (mode != GL_MODELVIEW && mode != GL_PROJECTION && mode != GL_TEXTURE) FAIL(GL_INVALID_ENUM); NOTE(playMode, { .u = mode }); d->fixed.matrixMode = (int)mode; }
static void playLoad(const Word *words) { glLoadMatrixf(&words[0].f); }
void glLoadMatrixf(const GLfloat *matrix) { SELF(); if (noteCall(playLoad, (const Word *)(const void *)matrix, 16)) return; Stack *stack = stackOf(d); memcpy(stack->all[stack->top].m, matrix, sizeof(Matrix)); CHANGED(); }
static void playMultiply(const Word *words) { glMultMatrixf(&words[0].f); }
void glMultMatrixf(const GLfloat *matrix) {
    SELF();
    if (noteCall(playMultiply, (const Word *)(const void *)matrix, 16)) return;
    Stack *stack = stackOf(d);
    Matrix own;
    memcpy(own.m, matrix, sizeof own);
    stack->all[stack->top] = product(&stack->all[stack->top], &own);
    CHANGED();
}
static void playPush(const Word *words) { (void)words; glPushMatrix(); }
void glPushMatrix(void) { SELF(); if (noteCall(playPush, NULL, 0)) return; Stack *stack = stackOf(d); if (stack->top + 1 >= deepest(d, stack)) FAIL(GL_STACK_OVERFLOW); stack->all[stack->top + 1] = stack->all[stack->top]; stack->top++; }
static void playPop(const Word *words) { (void)words; glPopMatrix(); }
void glPopMatrix(void) { SELF(); if (noteCall(playPop, NULL, 0)) return; Stack *stack = stackOf(d); if (!stack->top) FAIL(GL_STACK_UNDERFLOW); stack->top--; CHANGED(); }

static void multiplyBy(const double from[16]) { float own[16]; for (int index = 0; index < 16; index++) own[index] = (float)from[index]; glMultMatrixf(own); }
void glLoadIdentity(void) { glLoadMatrixf(same.m); }
void glLoadMatrixd(const GLdouble *matrix) { float own[16]; for (int index = 0; index < 16; index++) own[index] = (float)matrix[index]; glLoadMatrixf(own); }
void glMultMatrixd(const GLdouble *matrix) { multiplyBy(matrix); }
void glLoadTransposeMatrixf(const GLfloat *matrix) { Matrix own; memcpy(own.m, matrix, sizeof own); own = transposed(&own); glLoadMatrixf(own.m); }
void glMultTransposeMatrixf(const GLfloat *matrix) { Matrix own; memcpy(own.m, matrix, sizeof own); own = transposed(&own); glMultMatrixf(own.m); }
void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z) {
    double length = sqrt(x * x + y * y + z * z), turn = angle * 3.14159265358979323846 / 180, c = cos(turn), s = sin(turn), rest = 1 - c;
    if (!(length > 0)) return;
    x /= length; y /= length; z /= length;
    multiplyBy((double[16]){ x * x * rest + c, y * x * rest + z * s, x * z * rest - y * s, 0, x * y * rest - z * s, y * y * rest + c, y * z * rest + x * s, 0, x * z * rest + y * s, y * z * rest - x * s, z * z * rest + c, 0, 0, 0, 0, 1 });
}
void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z) { glRotated((double)angle, (double)x, (double)y, (double)z); }
void glScaled(GLdouble x, GLdouble y, GLdouble z) { multiplyBy((double[16]){ x, 0, 0, 0, 0, y, 0, 0, 0, 0, z, 0, 0, 0, 0, 1 }); }
void glScalef(GLfloat x, GLfloat y, GLfloat z) { glScaled((double)x, (double)y, (double)z); }
void glTranslated(GLdouble x, GLdouble y, GLdouble z) { multiplyBy((double[16]){ 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, x, y, z, 1 }); }
void glTranslatef(GLfloat x, GLfloat y, GLfloat z) { glTranslated((double)x, (double)y, (double)z); }
void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far) {
    SELF();
    if (left == right || bottom == top || near == far) FAIL(GL_INVALID_VALUE);
    multiplyBy((double[16]){ 2 / (right - left), 0, 0, 0, 0, 2 / (top - bottom), 0, 0, 0, 0, -2 / (far - near), 0, -(right + left) / (right - left), -(top + bottom) / (top - bottom), -(far + near) / (far - near), 1 });
}
void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far) {
    SELF();
    if (left == right || bottom == top || near == far || near <= 0 || far <= 0) FAIL(GL_INVALID_VALUE);
    multiplyBy((double[16]){ 2 * near / (right - left), 0, 0, 0, 0, 2 * near / (top - bottom), 0, 0, (right + left) / (right - left), (top + bottom) / (top - bottom), -(far + near) / (far - near), -1, 0, 0, -2 * far * near / (far - near), 0 });
}

// MARK: - Light and the like. Each function has its last form, which gets four numbers; the others become that.

static void widen(const GLfloat *from, int count, float to[4]) { for (int index = 0; index < 4; index++) to[index] = index < count ? from[index] : 0; }
static int lengthOfLight(GLenum name) { return name >= GL_AMBIENT && name <= GL_POSITION ? 4 : name == GL_SPOT_DIRECTION ? 3 : 1; }
static int lengthOfMaterial(GLenum name) { return name == GL_SHININESS ? 1 : 4; }
#define PLAY4(name) static void play##name(const Word *words) { name(words[0].u, words[1].u, &words[2].f); }
#define NOTE4(name, one, other, v) NOTE(play##name, { .u = one }, { .u = other }, { .f = (v)[0] }, { .f = (v)[1] }, { .f = (v)[2] }, { .f = (v)[3] })

static float *placeInLight(Light *light, GLenum name) {
    switch (name) {
    case GL_AMBIENT: return light->ambient;
    case GL_DIFFUSE: return light->diffuse;
    case GL_SPECULAR: return light->specular;
    case GL_POSITION: return light->position;
    case GL_SPOT_DIRECTION: return light->direction;
    case GL_SPOT_EXPONENT: return &light->exponent;
    case GL_SPOT_CUTOFF: return &light->cutoff;
    case GL_CONSTANT_ATTENUATION: case GL_LINEAR_ATTENUATION: case GL_QUADRATIC_ATTENUATION: return &light->shares[name - GL_CONSTANT_ATTENUATION];
    default: return NULL;
    }
}
PLAY4(glLightfv)
void glLightfv(GLenum number, GLenum name, const GLfloat *values) {
    SELF();
    float four[4], *place = number >= GL_LIGHT0 && number < GL_LIGHT0 + LIGHTS ? placeInLight(&d->fixed.light[number - GL_LIGHT0], name) : NULL;
    if (!place) FAIL(GL_INVALID_ENUM);
    int count = lengthOfLight(name);
    widen(values, count, four);
    if (count == 1 && (four[0] < 0 || (name == GL_SPOT_EXPONENT && four[0] > 128) || (name == GL_SPOT_CUTOFF && four[0] > 90 && four[0] != 180))) FAIL(GL_INVALID_VALUE);
    NOTE4(glLightfv, number, name, four);
    if (name == GL_POSITION || name == GL_SPOT_DIRECTION) transform(&d->models.all[d->models.top], four, four);       // it is where it is seen now
    memcpy(place, four, (size_t)count * sizeof *place);
    CHANGED();
}
void glLightf(GLenum light, GLenum name, GLfloat value) { SELF(); if (lengthOfLight(name) > 1) FAIL(GL_INVALID_ENUM); glLightfv(light, name, &value); }
void glLighti(GLenum light, GLenum name, GLint value) { glLightf(light, name, (float)value); }
void glLightiv(GLenum light, GLenum name, const GLint *values) { float four[4]; int count = lengthOfLight(name); for (int index = 0; index < count; index++) four[index] = name <= GL_SPECULAR ? (float)((2.0 * values[index] + 1) / 4294967295.0) : (float)values[index]; glLightfv(light, name, four); }
void glGetLightfv(GLenum number, GLenum name, GLfloat *values) { SELF(); const float *place = number >= GL_LIGHT0 && number < GL_LIGHT0 + LIGHTS ? placeInLight(&d->fixed.light[number - GL_LIGHT0], name) : NULL; if (!place) FAIL(GL_INVALID_ENUM); memcpy(values, place, (size_t)lengthOfLight(name) * sizeof *place); }

static void playModel(const Word *words) { glLightModelfv(words[0].u, &words[1].f); }
void glLightModelfv(GLenum name, const GLfloat *values) {
    SELF();
    float four[4];
    if (name != GL_LIGHT_MODEL_AMBIENT && name != GL_LIGHT_MODEL_LOCAL_VIEWER && name != GL_LIGHT_MODEL_TWO_SIDE) FAIL(GL_INVALID_ENUM);
    widen(values, name == GL_LIGHT_MODEL_AMBIENT ? 4 : 1, four);
    NOTE(playModel, { .u = name }, { .f = four[0] }, { .f = four[1] }, { .f = four[2] }, { .f = four[3] });
    if (name == GL_LIGHT_MODEL_AMBIENT) memcpy(d->fixed.around, four, sizeof four); else if (name == GL_LIGHT_MODEL_TWO_SIDE) d->fixed.isTwoSided = four[0] != 0; else d->fixed.isLocal = four[0] != 0;
    CHANGED();
}
void glLightModelf(GLenum name, GLfloat value) { SELF(); if (name == GL_LIGHT_MODEL_AMBIENT) FAIL(GL_INVALID_ENUM); glLightModelfv(name, &value); }
void glLightModeli(GLenum name, GLint value) { glLightModelf(name, (float)value); }

static float *placeInMaterial(Material *material, GLenum name) { return name == GL_AMBIENT ? material->ambient : name == GL_DIFFUSE ? material->diffuse : name == GL_SPECULAR ? material->specular : name == GL_EMISSION ? material->emission : name == GL_SHININESS ? &material->shininess : NULL; }
static void setMaterial(Fixed *fixed, int face, int name, const float four[4]) {
    for (int side = 0; side < 2; side++) if (face == GL_FRONT_AND_BACK || (face == GL_BACK) == side) for (int turn = 0; turn < (name == GL_AMBIENT_AND_DIFFUSE ? 2 : 1); turn++) {
        GLenum own = name == GL_AMBIENT_AND_DIFFUSE ? turn ? GL_DIFFUSE : GL_AMBIENT : (GLenum)name;
        memcpy(placeInMaterial(&fixed->material[side], own), four, (size_t)lengthOfMaterial(own) * sizeof *four);
    }
}
PLAY4(glMaterialfv)
void glMaterialfv(GLenum face, GLenum name, const GLfloat *values) {
    SELF();
    float four[4];
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) || (name != GL_AMBIENT_AND_DIFFUSE && !placeInMaterial(d->fixed.material, name))) FAIL(GL_INVALID_ENUM);
    widen(values, lengthOfMaterial(name), four);
    if (name == GL_SHININESS && (four[0] < 0 || four[0] > 128)) FAIL(GL_INVALID_VALUE);
    NOTE4(glMaterialfv, face, name, four);
    setMaterial(&d->fixed, (int)face, (int)name, four);
    CHANGED();
}
void glMaterialf(GLenum face, GLenum name, GLfloat value) { SELF(); if (name != GL_SHININESS) FAIL(GL_INVALID_ENUM); glMaterialfv(face, name, &value); }
void glMateriali(GLenum face, GLenum name, GLint value) { glMaterialf(face, name, (float)value); }
// A material that goes with the color: whatever that is now.
static void followColor(Desktop *d) { if (d->fixed.followsColor) { float four[4]; memcpy(four, d->gl->fixed[ColorSlot], sizeof four); setMaterial(&d->fixed, d->fixed.colorFace, d->fixed.colorPart, four); } }
void glGetMaterialfv(GLenum face, GLenum name, GLfloat *values) { SELF(); followColor(d); const float *place = face == GL_FRONT || face == GL_BACK ? placeInMaterial(&d->fixed.material[face == GL_BACK], name) : NULL; if (!place) FAIL(GL_INVALID_ENUM); memcpy(values, place, (size_t)lengthOfMaterial(name) * sizeof *place); }
static void playColorMaterial(const Word *words) { glColorMaterial(words[0].u, words[1].u); }
void glColorMaterial(GLenum face, GLenum part) {
    SELF();
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) || (part != GL_AMBIENT_AND_DIFFUSE && part != GL_AMBIENT && part != GL_DIFFUSE && part != GL_SPECULAR && part != GL_EMISSION)) FAIL(GL_INVALID_ENUM);
    NOTE(playColorMaterial, { .u = face }, { .u = part });
    followColor(d);
    d->fixed.colorFace = (int)face; d->fixed.colorPart = (int)part;
    CHANGED();
}
static void playShade(const Word *words) { glShadeModel(words[0].u); }
void glShadeModel(GLenum mode) { SELF(); if (mode != GL_FLAT && mode != GL_SMOOTH) FAIL(GL_INVALID_ENUM); NOTE(playShade, { .u = mode }); d->fixed.isStill = mode == GL_FLAT; }

static void playFog(const Word *words) { glFogfv(words[0].u, &words[1].f); }
void glFogfv(GLenum name, const GLfloat *values) {
    SELF();
    Fixed *fixed = &d->fixed;
    float four[4], *place = name == GL_FOG_COLOR ? fixed->fogColor : name == GL_FOG_DENSITY ? &fixed->fogDensity : name == GL_FOG_START ? &fixed->fogStart : name == GL_FOG_END ? &fixed->fogEnd : NULL;
    int count = name == GL_FOG_COLOR ? 4 : 1, kind = (int)values[0];
    if ((!place && name != GL_FOG_MODE) || (name == GL_FOG_MODE && kind != GL_LINEAR && kind != GL_EXP && kind != GL_EXP2)) FAIL(GL_INVALID_ENUM);
    if (name == GL_FOG_DENSITY && values[0] < 0) FAIL(GL_INVALID_VALUE);
    widen(values, count, four);
    NOTE(playFog, { .u = name }, { .f = four[0] }, { .f = four[1] }, { .f = four[2] }, { .f = four[3] });
    if (place) memcpy(place, four, (size_t)count * sizeof *place); else fixed->fogKind = kind;
    CHANGED();
}
void glFogf(GLenum name, GLfloat value) { SELF(); if (name == GL_FOG_COLOR) FAIL(GL_INVALID_ENUM); glFogfv(name, &value); }
void glFogi(GLenum name, GLint value) { glFogf(name, (float)value); }
static void playAlpha(const Word *words) { glAlphaFunc(words[0].u, words[1].f); }
void glAlphaFunc(GLenum function, GLfloat reference) { SELF(); if (function < GL_NEVER || function > GL_ALWAYS) FAIL(GL_INVALID_ENUM); NOTE(playAlpha, { .u = function }, { .f = reference }); d->fixed.alphaFunction = (int)function; d->fixed.alphaReference = mostOf(0, leastOf(1, reference)); }

static void playClip(const Word *words) { glClipPlane(words[0].u, (GLdouble[]){ (double)words[1].f, (double)words[2].f, (double)words[3].f, (double)words[4].f }); }
// A plane is seen from the eye like all else: with the inverse of the matrix, from the other side.
static void planeSeen(const Desktop *d, const float from[4], float to[4]) { Matrix inverse = inverseOf(&d->models.all[d->models.top]); inverse = transposed(&inverse); transform(&inverse, from, to); }
void glClipPlane(GLenum plane, const GLdouble *equation) {
    SELF();
    float four[4];
    if (plane < GL_CLIP_PLANE0 || plane >= GL_CLIP_PLANE0 + PLANES) FAIL(GL_INVALID_ENUM);
    for (int index = 0; index < 4; index++) four[index] = (float)equation[index];
    NOTE(playClip, { .u = plane }, { .f = four[0] }, { .f = four[1] }, { .f = four[2] }, { .f = four[3] });
    planeSeen(d, four, d->fixed.plane[plane - GL_CLIP_PLANE0]);
    CHANGED();
}

static Stage *stageOf(Desktop *d) { return d->gl->unit < STAGES ? &d->fixed.stage[d->gl->unit] : NULL; }
PLAY4(glTexEnvfv)
void glTexEnvfv(GLenum target, GLenum name, const GLfloat *values) {
    SELF();
    float four[4];
    int how = (int)values[0];
    if (target != GL_TEXTURE_ENV || (name != GL_TEXTURE_ENV_MODE && name != GL_TEXTURE_ENV_COLOR)) FAIL(GL_INVALID_ENUM);
    if (name == GL_TEXTURE_ENV_MODE && how != GL_MODULATE && how != GL_DECAL && how != GL_REPLACE && how != GL_BLEND && how != GL_ADD) FAIL(GL_INVALID_ENUM);
    widen(values, name == GL_TEXTURE_ENV_COLOR ? 4 : 1, four);
    NOTE4(glTexEnvfv, target, name, four);
    Stage *stage = stageOf(d);
    if (!stage) FAIL(GL_INVALID_OPERATION);
    if (name == GL_TEXTURE_ENV_COLOR) memcpy(stage->color, four, sizeof four); else stage->how = how;
    CHANGED();
}
void glTexEnvf(GLenum target, GLenum name, GLfloat value) { SELF(); if (name == GL_TEXTURE_ENV_COLOR) FAIL(GL_INVALID_ENUM); glTexEnvfv(target, name, &value); }
void glTexEnvi(GLenum target, GLenum name, GLint value) { glTexEnvf(target, name, (float)value); }
PLAY4(glTexGenfv)
void glTexGenfv(GLenum coordinate, GLenum name, const GLfloat *values) {
    SELF();
    float four[4];
    int axis = (int)(coordinate - GL_S), way = (int)values[0];
    if (coordinate < GL_S || coordinate > GL_Q || (name != GL_TEXTURE_GEN_MODE && name != GL_OBJECT_PLANE && name != GL_EYE_PLANE)) FAIL(GL_INVALID_ENUM);
    if (name == GL_TEXTURE_GEN_MODE && !(way == GL_OBJECT_LINEAR || way == GL_EYE_LINEAR || (way == GL_SPHERE_MAP && axis < 2) || ((way == GL_REFLECTION_MAP || way == GL_NORMAL_MAP) && axis < 3))) FAIL(GL_INVALID_ENUM);
    widen(values, name == GL_TEXTURE_GEN_MODE ? 1 : 4, four);
    NOTE4(glTexGenfv, coordinate, name, four);
    Stage *stage = stageOf(d);
    if (!stage) FAIL(GL_INVALID_OPERATION);
    if (name == GL_TEXTURE_GEN_MODE) stage->ways[axis] = way; else if (name == GL_OBJECT_PLANE) memcpy(stage->object[axis], four, sizeof four); else planeSeen(d, four, stage->eye[axis]);
    CHANGED();
}
void glTexGendv(GLenum coordinate, GLenum name, const GLdouble *values) { float four[4] = { 0 }; for (int index = 0; index < (name == GL_TEXTURE_GEN_MODE ? 1 : 4); index++) four[index] = (float)values[index]; glTexGenfv(coordinate, name, four); }
void glTexGenf(GLenum coordinate, GLenum name, GLfloat value) { SELF(); if (name != GL_TEXTURE_GEN_MODE) FAIL(GL_INVALID_ENUM); glTexGenfv(coordinate, name, &value); }
void glTexGeni(GLenum coordinate, GLenum name, GLint value) { glTexGenf(coordinate, name, (float)value); }

static void playPointSize(const Word *words) { glPointSize(words[0].f); }
void glPointSize(GLfloat size) { SELF(); if (!(size > 0)) FAIL(GL_INVALID_VALUE); NOTE(playPointSize, { .f = size }); d->fixed.pointSize = size; CHANGED(); }
static void playShapes(const Word *words) { glPolygonMode(words[0].u, words[1].u); }
void glPolygonMode(GLenum face, GLenum mode) {
    SELF();
    if ((face != GL_FRONT && face != GL_BACK && face != GL_FRONT_AND_BACK) || mode < GL_POINT || mode > GL_FILL) FAIL(GL_INVALID_ENUM);
    NOTE(playShapes, { .u = face }, { .u = mode });
    for (int side = 0; side < 2; side++) if (face == GL_FRONT_AND_BACK || (face == GL_BACK) == side) d->fixed.shapes[side] = (int)mode;
}

// MARK: - Switches, and what is asked

// isOn -1: it is only asked. The answer to that: whether it is on, or -1 if there is no such thing; else 0: there is none.
#define NONE (isOn < 0 ? -1 : 0)
int turnDesktop(int what, int isOn) {
    SELF(NONE);
    Fixed *fixed = &d->fixed;
    Stage *stage = stageOf(d);
    int bit = 0, *place = NULL;
    if (what >= GL_LIGHT0 && what < GL_LIGHT0 + LIGHTS) { place = &fixed->lights; bit = 1 << (what - GL_LIGHT0); }
    else if (what >= GL_CLIP_PLANE0 && what < GL_CLIP_PLANE0 + PLANES) { place = &fixed->planes; bit = 1 << (what - GL_CLIP_PLANE0); }
    else if (what >= GL_TEXTURE_GEN_S && what <= GL_TEXTURE_GEN_Q) { if (!stage) return NONE; place = &stage->makes; bit = 1 << (what - GL_TEXTURE_GEN_S); }
    else switch (what) {
    case GL_LIGHTING: place = &fixed->isLit; break;
    case GL_NORMALIZE: place = &fixed->isNormalized; break;
    case GL_RESCALE_NORMAL: place = &fixed->isRescaled; break;
    case GL_FOG: place = &fixed->hasFog; break;
    case GL_ALPHA_TEST: place = &fixed->testsAlpha; break;
    case GL_PRIMITIVE_RESTART: place = &d->breaks; break;
    case GL_COLOR_MATERIAL: followColor(d); place = &fixed->followsColor; break;
    case GL_TEXTURE_2D: if (!stage) { return NONE; } place = &stage->isFlat; break;
    case GL_TEXTURE_3D: if (!stage) { return NONE; } place = &stage->isDeep; break;
    case GL_TEXTURE_CUBE_MAP: if (!stage) { return NONE; } place = &stage->isCube; break;
    case GL_POINT_SMOOTH: case GL_LINE_SMOOTH: case GL_POLYGON_SMOOTH: case GL_LINE_STIPPLE: case GL_POLYGON_STIPPLE: case GL_MULTISAMPLE: case GL_POINT_SPRITE: case GL_PROGRAM_POINT_SIZE: case GL_FRAMEBUFFER_SRGB: case GL_TEXTURE_CUBE_MAP_SEAMLESS: case GL_COLOR_LOGIC_OP: return isOn >= 0;     // without effect
    default: return NONE;
    }
    if (isOn < 0) return bit ? (*place & bit) != 0 : *place;
    if (!bit) *place = isOn; else if (isOn) *place |= bit; else *place &= ~bit;
    CHANGED();
    return 1;
}
int isDesktopSwitch(int what) { return turnDesktop(what, -1) >= 0; }
int isDesktopOn(int what) { return turnDesktop(what, -1) == 1; }

int desktopState(int what, double *to) {
    SELF(0);
    const Fixed *fixed = &d->fixed;
    int unit = gl->unit < COORDINATES ? gl->unit : 0;
    #define ONE(value) to[0] = (double)(value); return 1
    #define SEVERAL(from, count) for (int index = 0; index < (count); index++) to[index] = (double)(from)[index]; return count
    #define FIXED(slot, count) for (int index = 0; index < (count); index++) to[index] = (double)gl->fixed[slot][index].f; return count
    switch (what) {
    case GL_MODELVIEW_MATRIX: SEVERAL(d->models.all[d->models.top].m, 16);
    case GL_PROJECTION_MATRIX: SEVERAL(d->projections.all[d->projections.top].m, 16);
    case GL_TEXTURE_MATRIX: SEVERAL(d->textures[unit].all[d->textures[unit].top].m, 16);
    case GL_TRANSPOSE_MODELVIEW_MATRIX: { Matrix own = transposed(&d->models.all[d->models.top]); SEVERAL(own.m, 16); }
    case GL_TRANSPOSE_PROJECTION_MATRIX: { Matrix own = transposed(&d->projections.all[d->projections.top]); SEVERAL(own.m, 16); }
    case GL_MODELVIEW_STACK_DEPTH: ONE(d->models.top + 1);
    case GL_PROJECTION_STACK_DEPTH: ONE(d->projections.top + 1);
    case GL_TEXTURE_STACK_DEPTH: ONE(d->textures[unit].top + 1);
    case GL_MAX_MODELVIEW_STACK_DEPTH: ONE(DEEPEST);
    case GL_MAX_PROJECTION_STACK_DEPTH: case GL_MAX_TEXTURE_STACK_DEPTH: ONE(4);
    case GL_MATRIX_MODE: ONE(fixed->matrixMode);
    case GL_CURRENT_COLOR: FIXED(ColorSlot, 4);
    case GL_CURRENT_SECONDARY_COLOR: FIXED(OtherColorSlot, 4);
    case GL_CURRENT_NORMAL: FIXED(NormalSlot, 3);
    case GL_CURRENT_TEXTURE_COORDS: FIXED(TextureSlot + unit, 4);
    case GL_SHADE_MODEL: ONE(fixed->isStill ? GL_FLAT : GL_SMOOTH);
    case GL_LIGHT_MODEL_AMBIENT: SEVERAL(fixed->around, 4);
    case GL_LIGHT_MODEL_TWO_SIDE: ONE(fixed->isTwoSided);
    case GL_LIGHT_MODEL_LOCAL_VIEWER: ONE(fixed->isLocal);
    case GL_COLOR_MATERIAL_FACE: ONE(fixed->colorFace);
    case GL_COLOR_MATERIAL_PARAMETER: ONE(fixed->colorPart);
    case GL_FOG_MODE: ONE(fixed->fogKind);
    case GL_FOG_COLOR: SEVERAL(fixed->fogColor, 4);
    case GL_FOG_DENSITY: ONE(fixed->fogDensity);
    case GL_FOG_START: ONE(fixed->fogStart);
    case GL_FOG_END: ONE(fixed->fogEnd);
    case GL_ALPHA_TEST_FUNC: ONE(fixed->alphaFunction);
    case GL_ALPHA_TEST_REF: ONE(fixed->alphaReference);
    case GL_POLYGON_MODE: SEVERAL(fixed->shapes, 2);
    case GL_POINT_SIZE: ONE(fixed->pointSize);
    case GL_POINT_SIZE_RANGE: to[0] = 1; to[1] = 1024; return 2;
    case GL_LINE_WIDTH_RANGE: to[0] = 1; to[1] = 16; return 2;
    case GL_MAX_LIGHTS: ONE(LIGHTS);
    case GL_MAX_CLIP_PLANES: ONE(PLANES);
    case GL_MAX_TEXTURE_UNITS: ONE(STAGES);
    case GL_MAX_TEXTURE_COORDS: ONE(COORDINATES);
    case GL_CLIENT_ACTIVE_TEXTURE: ONE(GL_TEXTURE0 + d->clientStage);
    case GL_LIST_BASE: ONE(fixed->listBase);
    case GL_LIST_INDEX: ONE(d->making);
    case GL_LIST_MODE: ONE(d->making ? d->isDoneToo ? GL_COMPILE_AND_EXECUTE : GL_COMPILE : 0);
    case GL_MAX_LIST_NESTING: ONE(NESTED_LISTS);
    case GL_ATTRIB_STACK_DEPTH: ONE(d->keptCount);
    case GL_MAX_ATTRIB_STACK_DEPTH: ONE(16);
    case GL_DOUBLEBUFFER: case GL_RGBA_MODE: ONE(1);
    case GL_DRAW_BUFFER: ONE(gl->drawn ? gl->drawn->draws[0] < 0 ? 0 : GL_COLOR_ATTACHMENT0 + gl->drawn->draws[0] : gl->ownDraw ? GL_BACK : 0);
    case GL_PRIMITIVE_RESTART_INDEX: ONE(d->breakIndex);
    case GL_CONTEXT_PROFILE_MASK: ONE(GL_CONTEXT_COMPATIBILITY_PROFILE_BIT);
    default: return 0;
    }
}

static void playPushAttrib(const Word *words) { glPushAttrib(words[0].u); }
void glPushAttrib(GLbitfield mask) {
    SELF();
    NOTE(playPushAttrib, { .u = mask });
    if (d->keptCount == 16) FAIL(GL_STACK_OVERFLOW);
    Kept *kept = malloc(sizeof *kept);
    if (!kept) FAIL(GL_OUT_OF_MEMORY);
    followColor(d);
    *kept = (Kept){ mask, d->fixed, *gl };
    d->kept[d->keptCount++] = kept;
}
static GlTexture *ifThere(const Gl *gl, GlTexture *texture, GlTexture *other) { for (const Thing *one = gl->things; one; one = one->next) if (one == (const Thing *)texture) return texture; return other; }
static void playPopAttrib(const Word *words) { (void)words; glPopAttrib(); }
void glPopAttrib(void) {
    SELF();
    if (noteCall(playPopAttrib, NULL, 0)) return;
    if (!d->keptCount) FAIL(GL_STACK_UNDERFLOW);
    Kept *kept = d->kept[--d->keptCount];
    const Fixed *old = &kept->fixed;
    const Gl *from = &kept->gl;
    Fixed *now = &d->fixed;
    GLbitfield mask = kept->mask;
    #define BACK(field) memcpy(&now->field, &old->field, sizeof now->field)
    #define BACK_GL(field) memcpy(&gl->field, &from->field, sizeof gl->field)
    if (mask & GL_CURRENT_BIT) { BACK_GL(fixed); BACK_GL(fixedKinds); }
    if (mask & GL_POINT_BIT) BACK(pointSize);
    if (mask & GL_LINE_BIT) BACK_GL(lineWidth);
    if (mask & GL_POLYGON_BIT) { BACK(shapes); BACK_GL(culls); BACK_GL(culled); BACK_GL(front); BACK_GL(offsets); BACK_GL(offsetFactor); BACK_GL(offsetUnits); }
    if (mask & GL_LIGHTING_BIT) { BACK(lights); BACK(isLit); BACK(followsColor); BACK(colorFace); BACK(colorPart); BACK(isTwoSided); BACK(isLocal); BACK(isStill); BACK(around); BACK(light); BACK(material); }
    if (mask & GL_FOG_BIT) { BACK(hasFog); BACK(fogKind); BACK(fogColor); BACK(fogDensity); BACK(fogStart); BACK(fogEnd); }
    if (mask & GL_DEPTH_BUFFER_BIT) { BACK_GL(tests); BACK_GL(depthFunction); BACK_GL(writesDepth); BACK_GL(clearDepth); }
    if (mask & GL_STENCIL_BUFFER_BIT) { BACK_GL(stencils); BACK_GL(stencil); BACK_GL(clearStencil); }
    if (mask & GL_VIEWPORT_BIT) { BACK_GL(viewport); BACK_GL(depthRange); }
    if (mask & GL_TRANSFORM_BIT) { BACK(matrixMode); BACK(planes); BACK(plane); BACK(isNormalized); BACK(isRescaled); }
    if (mask & GL_COLOR_BUFFER_BIT) { BACK(testsAlpha); BACK(alphaFunction); BACK(alphaReference); BACK_GL(blends); BACK_GL(blendEquation); BACK_GL(blendFrom); BACK_GL(blendTo); BACK_GL(blendColor); BACK_GL(clearColor); BACK_GL(colorMask); }
    if (mask & GL_SCISSOR_BIT) { BACK_GL(cuts); BACK_GL(scissor); }
    if (mask & GL_LIST_BIT) BACK(listBase);
    if (mask & GL_TEXTURE_BIT) {
        BACK(stage); BACK_GL(unit);
        for (int unit = 0; unit < UNITS; unit++) { gl->units[unit].flat = ifThere(gl, from->units[unit].flat, gl->units[unit].flat); gl->units[unit].cube = ifThere(gl, from->units[unit].cube, gl->units[unit].cube); gl->units[unit].deep = ifThere(gl, from->units[unit].deep, gl->units[unit].deep); }
    }
    if (mask & GL_ENABLE_BIT) {
        BACK(lights); BACK(isLit); BACK(followsColor); BACK(hasFog); BACK(testsAlpha); BACK(planes); BACK(isNormalized); BACK(isRescaled);
        for (int index = 0; index < STAGES; index++) { BACK(stage[index].isFlat); BACK(stage[index].isDeep); BACK(stage[index].isCube); BACK(stage[index].makes); }
        BACK_GL(culls); BACK_GL(tests); BACK_GL(stencils); BACK_GL(blends); BACK_GL(cuts); BACK_GL(offsets); BACK_GL(fadesByAlpha);
    }
    free(kept);
    CHANGED();
}

// MARK: - What programs find: uniforms whose names begin with gl_

static int copied(const float *from, int count, float *to) { memcpy(to, from, (size_t)count * sizeof *to); return count; }
static int partOfMaterial(const Material *material, const char *part, float *to) {
    if (strcmp(part, "shininess") == 0) { to[0] = material->shininess; return 1; }
    const float *from = strcmp(part, "ambient") == 0 ? material->ambient : strcmp(part, "diffuse") == 0 ? material->diffuse : strcmp(part, "specular") == 0 ? material->specular : material->emission;
    return copied(from, 4, to);
}
static int partOfLight(const Light *light, const char *part, float *to) {
    if (strcmp(part, "ambient") == 0) return copied(light->ambient, 4, to);
    if (strcmp(part, "diffuse") == 0) return copied(light->diffuse, 4, to);
    if (strcmp(part, "specular") == 0) return copied(light->specular, 4, to);
    if (strcmp(part, "position") == 0) return copied(light->position, 4, to);
    if (strcmp(part, "spotDirection") == 0) return copied(light->direction, 3, to);
    if (strcmp(part, "halfVector") == 0) {
        float length = (float)sqrt((double)(light->position[0] * light->position[0] + light->position[1] * light->position[1] + light->position[2] * light->position[2]));
        for (int axis = 0; axis < 3; axis++) to[axis] = (length > 0 ? light->position[axis] / length : 0) + (axis == 2);
        length = (float)sqrt((double)(to[0] * to[0] + to[1] * to[1] + to[2] * to[2]));
        for (int axis = 0; axis < 3 && length > 0; axis++) to[axis] /= length;
        to[3] = 1;
        return 4;
    }
    to[0] = strcmp(part, "spotExponent") == 0 ? light->exponent : strcmp(part, "spotCutoff") == 0 ? light->cutoff : strcmp(part, "spotCosCutoff") == 0 ? light->cutoff == 180 ? -1 : (float)cos((double)light->cutoff * 3.14159265358979323846 / 180)
        : strcmp(part, "constantAttenuation") == 0 ? light->shares[0] : strcmp(part, "linearAttenuation") == 0 ? light->shares[1] : light->shares[2];
    return 1;
}

static int valueOf(Desktop *d, const char *name, float *to) { // how many numbers; 0: it is not known. `to` has room for 128
    const Fixed *fixed = &d->fixed;
    const char *dot = strchr(name, '.'), *part = dot ? dot + 1 : "", *bracket = strchr(name, '[');
    int number = bracket && bracket[1] >= '0' && bracket[1] < '8' ? bracket[1] - '0' : 0;
    #define IS(word) (strcmp(name, word) == 0)
    #define BEGINS(word) (strncmp(name, word, sizeof(word) - 1) == 0)
    const Matrix *model = &d->models.all[d->models.top], *projection = &d->projections.all[d->projections.top];
    if (IS("gl_NormalMatrix") || IS("gl_NormalScale")) {
        Matrix inverse = inverseOf(model);
        if (IS("gl_NormalScale")) { float length = (float)sqrt((double)(inverse.m[2] * inverse.m[2] + inverse.m[6] * inverse.m[6] + inverse.m[10] * inverse.m[10])); to[0] = length > 0 ? 1 / length : 1; return 1; }
        for (int column = 0; column < 3; column++) for (int row = 0; row < 3; row++) to[column * 3 + row] = inverse.m[row * 4 + column];
        return 9;
    }
    if (IS("gl_TextureMatrix")) { for (int index = 0; index < COORDINATES; index++) memcpy(to + index * 16, d->textures[index].all[d->textures[index].top].m, sizeof(Matrix)); return COORDINATES * 16; }
    if (BEGINS("gl_ModelView") || BEGINS("gl_Projection")) {
        Matrix own = BEGINS("gl_ModelViewProjection") ? product(projection, model) : BEGINS("gl_ModelView") ? *model : *projection;
        if (strstr(name, "Inverse")) own = inverseOf(&own);
        if (strstr(name, "Transpose")) own = transposed(&own);
        return copied(own.m, 16, to);
    }
    if (BEGINS("gl_LightSource[")) return partOfLight(&fixed->light[number], part, to);
    if (BEGINS("gl_FrontMaterial.") || BEGINS("gl_BackMaterial.")) return partOfMaterial(&fixed->material[BEGINS("gl_Back")], part, to);
    if (BEGINS("gl_FrontLightProduct[") || BEGINS("gl_BackLightProduct[")) {
        float light[4];
        partOfMaterial(&fixed->material[BEGINS("gl_Back")], part, to);
        partOfLight(&fixed->light[number], part, light);
        for (int channel = 0; channel < 4; channel++) to[channel] *= light[channel];
        return 4;
    }
    if (BEGINS("gl_FrontLightModelProduct.") || BEGINS("gl_BackLightModelProduct.")) { const Material *material = &fixed->material[BEGINS("gl_Back")]; for (int channel = 0; channel < 4; channel++) to[channel] = channel < 3 ? material->emission[channel] + material->ambient[channel] * fixed->around[channel] : material->diffuse[3]; return 4; }
    if (BEGINS("gl_LightModel.")) return copied(fixed->around, 4, to);
    if (IS("gl_ClipPlane")) return copied(fixed->plane[0], PLANES * 4, to);
    if (BEGINS("gl_Point.")) { to[0] = fixed->pointSize; return 1; }
    if (BEGINS("gl_DepthRange.")) { const float *range = d->gl->depthRange; to[0] = strcmp(part, "near") == 0 ? range[0] : strcmp(part, "far") == 0 ? range[1] : range[1] - range[0]; return 1; }
    if (IS("gl_TextureEnvColor")) { for (int index = 0; index < STAGES; index++) memcpy(to + index * 4, fixed->stage[index].color, 16); return STAGES * 4; }
    if (BEGINS("gl_EyePlane") || BEGINS("gl_ObjectPlane")) {
        int axis = (int)(strchr("STRQ", name[strlen(name) - 1]) - "STRQ");
        for (int index = 0; index < STAGES; index++) memcpy(to + index * 4, BEGINS("gl_Eye") ? fixed->stage[index].eye[axis] : fixed->stage[index].object[axis], 16);
        return STAGES * 4;
    }
    if (BEGINS("gl_Fog.")) {
        if (strcmp(part, "color") == 0) return copied(fixed->fogColor, 4, to);
        to[0] = strcmp(part, "density") == 0 ? fixed->fogDensity : strcmp(part, "start") == 0 ? fixed->fogStart : strcmp(part, "end") == 0 ? fixed->fogEnd : fixed->fogEnd != fixed->fogStart ? 1 / (fixed->fogEnd - fixed->fogStart) : 0;
        return 1;
    }
    return 0;
}

static void showState(Desktop *d, GlProgram *program) {
    if (program->stateSeen == d->state) return;
    program->stateSeen = d->state;
    followColor(d);
    for (int index = 0; index < program->uniformCount; index++) {
        const GlUniform *uniform = &program->uniformList[index];
        float own[128];
        if (strncmp(uniform->name, "gl_", 3) != 0) continue;
        int count = valueOf(d, uniform->name, own), most = uniform->count * uniform->words;
        for (int side = 0; side < 2 && count; side++) if (uniform->fields[side]) memcpy(program->uniforms[side] + uniform->fields[side]->slot, own, (size_t)(count < most ? count : most) * sizeof *own);
    }
}

// MARK: - A program for those who have none

enum { NoTexture, FlatTexture, DeepTexture, CubeTexture };
enum { WithColors, WithAlpha, OnlyAlpha };
typedef struct { uint8_t isLit, lights, spots, places, isTwoSided, isLocal, isNormalized, isRescaled, follows, followPart, isStill, fog, alpha, planes; struct { uint8_t kind, holds, how, makes, ways[4]; } stage[STAGES]; } Key;
_Static_assert(sizeof(Key) <= sizeof ((Made *)0)->key, "a key has to fit");

static uint8_t nameFrom(int value, const int *list, int count) { for (int index = 0; index < count; index++) if (list[index] == value) return (uint8_t)index; return 0; }
static const int hows[] = { GL_MODULATE, GL_DECAL, GL_REPLACE, GL_BLEND, GL_ADD }, waysMade[] = { GL_OBJECT_LINEAR, GL_EYE_LINEAR, GL_SPHERE_MAP, GL_REFLECTION_MAP, GL_NORMAL_MAP }, parts[] = { GL_AMBIENT_AND_DIFFUSE, GL_AMBIENT, GL_DIFFUSE, GL_SPECULAR, GL_EMISSION };

static Key keyOf(const Desktop *d) {
    const Fixed *fixed = &d->fixed;
    Key key;
    memset(&key, 0, sizeof key);
    key.isStill = (uint8_t)fixed->isStill;
    if (fixed->isLit) {
        key.isLit = 1; key.lights = (uint8_t)fixed->lights; key.isTwoSided = (uint8_t)fixed->isTwoSided; key.isLocal = (uint8_t)fixed->isLocal;
        for (int index = 0; index < LIGHTS; index++) if (fixed->lights >> index & 1) { if (fixed->light[index].position[3] != 0) key.places |= (uint8_t)(1 << index); if (fixed->light[index].cutoff != 180) key.spots |= (uint8_t)(1 << index); }
        if (fixed->followsColor) { key.follows = fixed->colorFace == GL_FRONT_AND_BACK ? 3 : fixed->colorFace == GL_BACK ? 2 : 1; key.followPart = nameFrom(fixed->colorPart, parts, 5); }
    }
    key.isNormalized = (uint8_t)fixed->isNormalized; key.isRescaled = (uint8_t)fixed->isRescaled;
    if (fixed->hasFog) key.fog = fixed->fogKind == GL_LINEAR ? 1 : fixed->fogKind == GL_EXP ? 2 : 3;
    if (fixed->testsAlpha && fixed->alphaFunction != GL_ALWAYS) key.alpha = (uint8_t)(fixed->alphaFunction - GL_NEVER + 1);
    key.planes = (uint8_t)fixed->planes;
    for (int unit = 0; unit < STAGES; unit++) {
        const Stage *stage = &fixed->stage[unit];
        int kind = stage->isCube ? CubeTexture : stage->isDeep ? DeepTexture : stage->isFlat ? FlatTexture : NoTexture;
        const GlTexture *texture = kind == CubeTexture ? d->gl->units[unit].cube : kind == DeepTexture ? d->gl->units[unit].deep : d->gl->units[unit].flat;
        const TextureUse use = { .shape = kind == CubeTexture ? SamplerCube : kind == DeepTexture ? SamplerDeep : SamplerFlat };
        const Word word = { .i = unit };
        if (!kind || !texture || !boundTo(d->gl, &use, &word).isReady) continue;       // one that is not whole is as if it were switched off
        const Plane *plane = &texture->levels[0][texture->looking.base];
        key.stage[unit].kind = (uint8_t)kind;
        key.stage[unit].holds = plane->format == GL_ALPHA ? OnlyAlpha : plane->channels < 4 || plane->format == GL_LUMINANCE || plane->store == StoreDepth ? WithColors : WithAlpha;
        key.stage[unit].how = nameFrom(stage->how, hows, 5);
        key.stage[unit].makes = (uint8_t)stage->makes;
        for (int axis = 0; axis < 4; axis++) if (stage->makes >> axis & 1) key.stage[unit].ways[axis] = nameFrom(stage->ways[axis], waysMade, 5);
    }
    return key;
}

static void add(Buffer *to, const char *format, ...) __attribute__((format(printf, 2, 3)));
static void add(Buffer *to, const char *format, ...) {
    char line[700];
    va_list values;
    va_start(values, format);
    int length = vsnprintf(line, sizeof line, format, values);
    va_end(values);
    addToBuffer(to, line, (size_t)(length < (int)sizeof line ? length : (int)sizeof line - 1));
}

static void writeCorners(Buffer *to, const Key *key) {
    int isAny = key->fog || key->planes || key->isLit, usesNormal = key->isLit;
    for (int unit = 0; unit < STAGES; unit++) if (key->stage[unit].kind) for (int axis = 0; axis < 4; axis++) if (key->stage[unit].makes >> axis & 1) { isAny = 1; usesNormal |= key->stage[unit].ways[axis] >= 2; }
    add(to, "#version 120\n%svarying vec4 front; %svarying vec4 back; varying float deep; varying vec3 near[2];\n", key->isStill ? "flat " : "", key->isStill ? "flat " : "");
    for (int unit = 0; unit < STAGES; unit++) if (key->stage[unit].kind) add(to, "varying vec4 at%d;\n", unit);
    if (key->isLit) {
        add(to, "vec4 lit(vec3 n, vec3 eye, vec4 ambient, vec4 diffuse, vec4 specular, vec4 emission, float shininess) {\nvec3 sum = emission.rgb + ambient.rgb * gl_LightModel.ambient.rgb, way, toEye = %s; float share, facing, shine;\n", key->isLocal ? "normalize(-eye)" : "vec3(0.0, 0.0, 1.0)");
        for (int index = 0; index < LIGHTS; index++) if (key->lights >> index & 1) {
            if (key->places >> index & 1) add(to, "way = gl_LightSource[%d].position.xyz / gl_LightSource[%d].position.w - eye; share = length(way); way /= share; share = 1.0 / (gl_LightSource[%d].constantAttenuation + share * (gl_LightSource[%d].linearAttenuation + share * gl_LightSource[%d].quadraticAttenuation));\n", index, index, index, index, index);
            else add(to, "way = normalize(gl_LightSource[%d].position.xyz); share = 1.0;\n", index);
            if (key->spots >> index & 1) add(to, "facing = dot(-way, normalize(gl_LightSource[%d].spotDirection)); share *= facing >= gl_LightSource[%d].spotCosCutoff ? pow(max(facing, 0.0), gl_LightSource[%d].spotExponent) : 0.0;\n", index, index, index);
            add(to, "facing = dot(n, way); shine = facing > 0.0 ? pow(max(dot(n, normalize(way + toEye)), 0.0), shininess) : 0.0;\n");
            add(to, "sum += share * (ambient.rgb * gl_LightSource[%d].ambient.rgb + max(facing, 0.0) * diffuse.rgb * gl_LightSource[%d].diffuse.rgb + shine * specular.rgb * gl_LightSource[%d].specular.rgb);\n", index, index, index);
        }
        add(to, "return clamp(vec4(sum, diffuse.a), 0.0, 1.0);\n}\n");
    }
    add(to, "void main() {\ngl_Position = ftransform();\n");
    if (isAny) add(to, "vec4 whole = gl_ModelViewMatrix * gl_Vertex; vec3 eye = whole.xyz / whole.w;\n");
    if (usesNormal) add(to, "vec3 n = gl_NormalMatrix * gl_Normal;%s\n", key->isNormalized ? " n = normalize(n);" : key->isRescaled ? " n *= gl_NormalScale;" : "");
    if (!key->isLit) add(to, "front = back = clamp(gl_Color, 0.0, 1.0);\n");
    else for (int side = 0; side <= key->isTwoSided; side++) {
        const char *name = side ? "gl_BackMaterial" : "gl_FrontMaterial";
        int part = key->follows >> side & 1 ? parts[key->followPart] : 0;
        add(to, "%s = lit(%s, eye, ", side ? "back" : "front", side ? "-n" : "n");
        if (part == GL_AMBIENT || part == GL_AMBIENT_AND_DIFFUSE) add(to, "gl_Color, "); else add(to, "%s.ambient, ", name);
        if (part == GL_DIFFUSE || part == GL_AMBIENT_AND_DIFFUSE) add(to, "gl_Color, "); else add(to, "%s.diffuse, ", name);
        if (part == GL_SPECULAR) add(to, "gl_Color, "); else add(to, "%s.specular, ", name);
        if (part == GL_EMISSION) add(to, "gl_Color, "); else add(to, "%s.emission, ", name);
        add(to, "%s.shininess);\n", name);
    }
    if (key->isLit && !key->isTwoSided) add(to, "back = front;\n");
    if (key->fog) add(to, "deep = abs(eye.z);\n");
    for (int plane = 0; plane < PLANES; plane++) if (key->planes >> plane & 1) add(to, "near[%d].%c = dot(gl_ClipPlane[%d], whole);\n", plane / 3, "xyz"[plane % 3], plane);
    for (int unit = 0; unit < STAGES; unit++) {
        if (!key->stage[unit].kind) continue;
        add(to, "{ vec4 c = gl_MultiTexCoord%d;\n", unit);
        int needsWay = 0;
        for (int axis = 0; axis < 4; axis++) if (key->stage[unit].makes >> axis & 1) needsWay |= key->stage[unit].ways[axis] == 2 || key->stage[unit].ways[axis] == 3;
        if (needsWay) add(to, "vec3 r = reflect(normalize(eye), n); float m = 2.0 * sqrt(r.x * r.x + r.y * r.y + (r.z + 1.0) * (r.z + 1.0));\n");
        for (int axis = 0; axis < 4; axis++) if (key->stage[unit].makes >> axis & 1) {
            char letter = "stpq"[axis], big = "STRQ"[axis];
            switch (key->stage[unit].ways[axis]) {
            case 0: add(to, "c.%c = dot(gl_ObjectPlane%c[%d], gl_Vertex);\n", letter, big, unit); break;
            case 1: add(to, "c.%c = dot(gl_EyePlane%c[%d], whole);\n", letter, big, unit); break;
            case 2: add(to, "c.%c = r.%c / m + 0.5;\n", letter, letter); break;
            case 3: add(to, "c.%c = r.%c;\n", letter, letter); break;
            default: add(to, "c.%c = n.%c;\n", letter, letter); break;
            }
        }
        add(to, "at%d = gl_TextureMatrix[%d] * c; }\n", unit, unit);
    }
    add(to, "}\n");
}

static void writePixels(Buffer *to, const Key *key) {
    add(to, "#version 120\n%svarying vec4 front; %svarying vec4 back; varying float deep; varying vec3 near[2];\n", key->isStill ? "flat " : "", key->isStill ? "flat " : "");
    for (int unit = 0; unit < STAGES; unit++) if (key->stage[unit].kind) add(to, "varying vec4 at%d; uniform %s unit%d;\n", unit, key->stage[unit].kind == CubeTexture ? "samplerCube" : key->stage[unit].kind == DeepTexture ? "sampler3D" : "sampler2D", unit);
    if (key->alpha) add(to, "uniform float least;\n");
    add(to, "void main() {\n");
    for (int plane = 0; plane < PLANES; plane++) if (key->planes >> plane & 1) add(to, "if (near[%d].%c < 0.0) discard;\n", plane / 3, "xyz"[plane % 3]);
    add(to, "vec4 color = %s;\n", key->isTwoSided ? "gl_FrontFacing ? front : back" : "front");
    for (int unit = 0; unit < STAGES; unit++) {
        if (!key->stage[unit].kind) continue;
        add(to, "{ vec4 t = %s(unit%d, at%d%s);\n", key->stage[unit].kind == CubeTexture ? "textureCube" : key->stage[unit].kind == DeepTexture ? "texture3DProj" : "texture2DProj", unit, unit, key->stage[unit].kind == CubeTexture ? ".xyz" : "");
        int holds = key->stage[unit].holds, how = hows[key->stage[unit].how];
        if (holds != OnlyAlpha) switch (how) {
        case GL_MODULATE: add(to, "color.rgb *= t.rgb;\n"); break;
        case GL_REPLACE: add(to, "color.rgb = t.rgb;\n"); break;
        case GL_DECAL: add(to, holds == WithAlpha ? "color.rgb = mix(color.rgb, t.rgb, t.a);\n" : "color.rgb = t.rgb;\n"); break;
        case GL_BLEND: add(to, "color.rgb = mix(color.rgb, gl_TextureEnvColor[%d].rgb, t.rgb);\n", unit); break;
        default: add(to, "color.rgb = min(color.rgb + t.rgb, 1.0);\n"); break;
        }
        if (holds != WithColors && how != GL_DECAL) add(to, how == GL_REPLACE ? "color.a = t.a;\n" : "color.a *= t.a;\n");
        add(to, "}\n");
    }
    if (key->fog) add(to, "color.rgb = mix(gl_Fog.color.rgb, color.rgb, clamp(%s, 0.0, 1.0));\n", key->fog == 1 ? "(gl_Fog.end - deep) * gl_Fog.scale" : key->fog == 2 ? "exp(-gl_Fog.density * deep)" : "exp(-gl_Fog.density * gl_Fog.density * deep * deep)");
    static const char *const tests[] = { "", "true", "color.a >= least", "color.a != least", "color.a > least", "color.a <= least", "color.a == least", "color.a < least" };       // that it does not hold
    if (key->alpha) add(to, "if (%s) discard;\n", tests[key->alpha]);
    add(to, "gl_FragColor = color;\n}\n");
}

static GlProgram *programFor(Desktop *d) {
    Gl *gl = d->gl;
    Key key = keyOf(d);
    Made **link = &d->made, *made;
    while ((made = *link) && memcmp(made->key, &key, sizeof key) != 0) link = &made->next;
    if (!made) {
        made = calloc(1, sizeof *made);
        GlProgram *program = made ? makeGlThing(gl, ThingProgram, 0) : NULL;
        if (!program) { free(made); return NULL; }
        memcpy(made->key, &key, sizeof key);
        made->program = program;
        for (int side = 0; side < 2; side++) {
            Buffer text = { 0 };
            GlShader *shader = makeGlThing(gl, ThingShader, side ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER);
            if (side) writePixels(&text, &key); else writeCorners(&text, &key);
            if (shader) { shader->source = text.bytes; shader->shader = readShader(text.bytes, side ? PixelShader : CornerShader, 3); } else freeBuffer(&text);
            if (shader && shader->shader && shader->shader->problem) fprintf(stderr, "OpenGL: %s", shader->shader->problem);
            program->attached[side] = shader;
        }
        linkGl(gl, program);
        if (!program->isLinked) fprintf(stderr, "OpenGL: %s\n", program->problem ? program->problem : "there is no program for it");
        for (int index = 0; index < program->uniformCount; index++) {
            const GlUniform *uniform = &program->uniformList[index];
            if (strncmp(uniform->name, "unit", 4) == 0) for (int side = 0; side < 2; side++) if (uniform->fields[side]) program->uniforms[side][uniform->fields[side]->slot].i = uniform->name[4] - '0';
        }
    } else *link = made->next;
    made->next = d->made;           // the last one first, as it is mostly wanted again
    d->made = made;
    if (!made->program->isLinked) return NULL;
    if (key.alpha) for (int index = 0; index < made->program->uniformCount; index++) { const GlUniform *uniform = &made->program->uniformList[index]; if (strcmp(uniform->name, "least") == 0 && uniform->fields[1]) made->program->uniforms[1][uniform->fields[1]->slot].f = d->fixed.alphaReference; }
    return made->program;
}

// MARK: - Drawing

// Room in a buffer of our own for something that is drawn once.
static uint8_t *fill(Desktop *d, GlBuffer *buffer, size_t *room, size_t bytes) {
    if (bytes > *room) {
        uint8_t *fresh = malloc(bytes + bytes / 2 + 1);
        if (!fresh) { glFail(d->gl, GL_OUT_OF_MEMORY); return NULL; }
        free(buffer->bytes);
        buffer->bytes = fresh;
        *room = bytes + bytes / 2;
    }
    buffer->length = bytes;
    buffer->isSent = buffer->isOnCard = 0;
    return buffer->bytes;
}

static size_t bytesOf(int type) { return type == GL_BYTE || type == GL_UNSIGNED_BYTE ? 1 : type == GL_SHORT || type == GL_UNSIGNED_SHORT || type == GL_HALF_FLOAT ? 2 : type == GL_DOUBLE ? 8 : 4; }
static size_t bytesOfOne(const GlArray *array) { return array->type == GL_INT_2_10_10_10_REV || array->type == GL_UNSIGNED_INT_2_10_10_10_REV ? 4 : bytesOf(array->type) * (size_t)array->size; }
static const uint8_t *addressOf(const GlArray *array, size_t number) { return (const uint8_t *)(uintptr_t)array->offset + number * (array->stride ? (size_t)array->stride : bytesOfOne(array)); }

// Those arrays that are in a program's own memory, from corner `least` to `most`, go into a buffer; `own` has the arrays as they are drawn from then. 0: there is no memory.
static int bringArrays(Desktop *d, GlArrays *own, uint32_t least, uint32_t most, int copies) {
    size_t bytes = 0;
    for (int slot = 0; slot < ATTRIBUTES; slot++) {
        const GlArray *array = &own->arrays[slot];
        if (!array->isOn || !array->isHere) continue;
        size_t count = array->divisor ? (size_t)(copies - 1) / (size_t)array->divisor + 1 : (size_t)(most - least) + 1, one = array->type == GL_DOUBLE ? (size_t)array->size * 4 : (bytesOfOne(array) + 3) / 4 * 4;
        bytes += count * one;
    }
    uint8_t *to = fill(d, d->corner, &d->cornerBytes, bytes);
    if (!to) return 0;
    for (int slot = 0; slot < ATTRIBUTES; slot++) {
        GlArray *array = &own->arrays[slot];
        if (!array->isOn) continue;
        if (!array->isHere) { if (!array->divisor) array->offset += least * (array->stride ? (size_t)array->stride : bytesOfOne(array)); continue; }
        size_t first = array->divisor ? 0 : least, count = array->divisor ? (size_t)(copies - 1) / (size_t)array->divisor + 1 : (size_t)(most - least) + 1, size = bytesOfOne(array), one = array->type == GL_DOUBLE ? (size_t)array->size * 4 : (size + 3) / 4 * 4;
        const GlArray from = *array;
        for (size_t index = 0; index < count; index++, to += one) {
            const uint8_t *place = addressOf(&from, first + index);
            if (from.type != GL_DOUBLE) { memcpy(to, place, size); continue; }
            for (int part = 0; part < from.size; part++) { double wide; memcpy(&wide, place + part * 8, 8); float value = (float)wide; memcpy(to + part * 4, &value, 4); }
        }
        array->buffer = d->corner;
        array->isHere = 0;
        array->offset = (size_t)(to - count * one - d->corner->bytes);
        array->stride = (int)one;
        if (from.type == GL_DOUBLE) array->type = GL_FLOAT;
    }
    return 1;
}

typedef struct { uint32_t *list; size_t count, room; int isBad; } Indices;
static void put(Indices *to, uint32_t index) {
    if (to->count == to->room) {
        size_t room = to->room ? to->room * 2 : 1024;
        uint32_t *grown = realloc(to->list, room * sizeof *grown);
        if (!grown) { to->isBad = 1; return; }
        to->list = grown;
        to->room = room;
    }
    to->list[to->count++] = index;
}
static void putThree(Indices *to, uint32_t a, uint32_t b, uint32_t c) { put(to, a); put(to, b); put(to, c); }
static void putRound(Indices *to, const uint32_t *corners, int count, int shape) { for (int index = 0; index < count; index++) { put(to, corners[index]); if (shape == GL_LINE) put(to, corners[(index + 1) % count]); } }

// One run of corners as triangles, or as their edges or corners. The last of three gives a flat color, and here that is the one the old shapes say.
static void putShapes(Indices *to, int mode, const uint32_t *from, int count, int shape) {
    if (mode == GL_POLYGON) {
        if (count < 3) return;
        if (shape != GL_FILL) { putRound(to, from, count, shape); return; }
        for (int index = 1; index + 1 < count; index++) putThree(to, from[index], from[index + 1], from[0]);
        return;
    }
    if (mode == GL_QUADS || mode == GL_QUAD_STRIP) {
        int step = mode == GL_QUADS ? 4 : 2;
        for (int index = 0; index + 3 < count; index += step) {
            uint32_t four[4] = { from[index], from[index + 1], from[index + (mode == GL_QUADS ? 2 : 3)], from[index + (mode == GL_QUADS ? 3 : 2)] };
            if (shape != GL_FILL) putRound(to, four, 4, shape);
            else if (mode == GL_QUADS) { putThree(to, four[0], four[1], four[3]); putThree(to, four[1], four[2], four[3]); }
            else { putThree(to, four[0], four[1], four[2]); putThree(to, four[3], four[0], four[2]); }
        }
        return;
    }
    for (int index = 0; index + 2 < count; index += mode == GL_TRIANGLES ? 3 : 1) {
        uint32_t three[3] = { mode == GL_TRIANGLE_FAN ? from[0] : from[index + (mode == GL_TRIANGLE_STRIP && index & 1)], from[index + (mode == GL_TRIANGLE_STRIP && index & 1 ? 0 : 1)], from[index + 2] };
        putRound(to, three, 3, shape);
    }
}

#define BREAK 0xFFFFFFFFu
static int gather(Desktop *d, Indices *to, int mode, int first, int count, int type, const void *indices, int base) { // the indices as numbers of 32 bits; 0: it is a mistake, and said
    Gl *gl = d->gl;
    GlBuffer *elements = gl->arrays->elements;
    size_t size = type == GL_UNSIGNED_BYTE ? 1 : type == GL_UNSIGNED_SHORT ? 2 : 4;
    const uint8_t *from = indices;
    if (type && elements) {
        size_t offset = (size_t)(uintptr_t)indices;
        if (offset % size || offset > elements->length || (size_t)count * size > elements->length - offset) { glFail(gl, GL_INVALID_OPERATION); return 0; }
        useBufferHere(elements, 0);
        from = elements->bytes + offset;
    }
    (void)mode;
    uint32_t last = size == 1 ? 0xFF : size == 2 ? 0xFFFF : BREAK, end = gl->breaks ? last : d->breakIndex;
    int breaks = type && (gl->breaks || d->breaks);
    for (int index = 0; index < count; index++) {
        uint32_t number = (uint32_t)(first + index);
        if (type) { if (size == 1) number = from[index]; else if (size == 2) { uint16_t two; memcpy(&two, from + index * 2, 2); number = two; } else memcpy(&number, from + (size_t)index * 4, 4); }
        put(to, breaks && number == end ? BREAK : number + (uint32_t)base);
    }
    if (to->isBad) glFail(gl, GL_OUT_OF_MEMORY);
    return !to->isBad;
}

static void noteArrays(Desktop *d, int mode, int first, int count, int type, const void *indices, int base);

void drawSpace(int mode, int first, int count, int type, const void *indices, int copies, int base) {
    Desktop *d = desk;
    Gl *gl = d->gl;
    GlProgram *own = gl->program;
    GlArrays *arrays = gl->arrays;
    int isHere = type && !arrays->elements, isShape = mode >= GL_TRIANGLES, shape = gl->isDesktop && isShape ? d->fixed.shapes[0] : GL_FILL, breaks = gl->breaks;
    if (mode < 0 || mode > (gl->isDesktop ? GL_POLYGON : GL_TRIANGLE_FAN)) { glFail(gl, GL_INVALID_ENUM); return; }
    if (d->isBegun) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (d->making && !d->isPlaying && count > 0) { noteArrays(d, mode, first, count, type, indices, base); if (!d->isDoneToo) return; }
    for (int slot = 0; slot < ATTRIBUTES; slot++) isHere |= arrays->arrays[slot].isOn && arrays->arrays[slot].isHere;
    if (gl->isDesktop) {
        if (!own) gl->program = programFor(d);
        if (!gl->program) { glFail(gl, GL_OUT_OF_MEMORY); return; }
        showState(d, gl->program);
    }
    if ((!isHere && mode <= GL_TRIANGLE_FAN && shape == GL_FILL && !base && !(type && d->breaks)) || first < 0 || count <= 0 || copies <= 0 || !gl->program || (type && type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT && type != GL_UNSIGNED_INT)) {
        drawGl(gl, mode, first, count, type, (size_t)(uintptr_t)indices, copies);       // which says what is wrong
        gl->program = own;
        return;
    }
    Indices given = { 0 }, shapes = { 0 }, *used = &given;
    GlArrays changed = *arrays;
    int changes = mode > GL_TRIANGLE_FAN || shape != GL_FILL, isDone = !(type || changes) || gather(d, &given, mode, first, count, type, indices, base);
    if (isDone && changes) {
        for (size_t from = 0, to; from < given.count; from = to + 1) {
            for (to = from; to < given.count && (given.list[to] != BREAK || !type); to++) {}
            putShapes(&shapes, mode, given.list + from, (int)(to - from), shape);
        }
        mode = shape == GL_POINT ? GL_POINTS : shape == GL_LINE ? GL_LINES : GL_TRIANGLES;
        used = &shapes;
        if (shapes.isBad) { glFail(gl, GL_OUT_OF_MEMORY); isDone = 0; }
    }
    uint32_t least = (uint32_t)first, most = (uint32_t)first + (uint32_t)count - 1;
    if (type || changes) {
        least = BREAK; most = 0;
        for (size_t index = 0; index < used->count; index++) if (used->list[index] != BREAK) { if (used->list[index] < least) least = used->list[index]; if (used->list[index] > most) most = used->list[index]; }
        isDone = isDone && least <= most;
    }
    int needsNumbers = gl->program->isLinked && gl->program->shaders[0]->number >= 0;
    if (isDone && isHere) {
        if (needsNumbers) least = 0;
        isDone = bringArrays(d, &changed, least, most, copies);
    } else least = 0;
    if (isDone && (type || changes)) {
        uint32_t *to = (uint32_t *)(void *)fill(d, d->element, &d->elementBytes, used->count * 4);
        if (to) {
            for (size_t index = 0; index < used->count; index++) to[index] = used->list[index] == BREAK ? BREAK : used->list[index] - least;
            changed.elements = d->element;
            gl->arrays = &changed;
            gl->breaks = 1;
            drawGl(gl, mode, 0, (int)used->count, GL_UNSIGNED_INT, 0, copies);
        }
    } else if (isDone) {
        gl->arrays = &changed;
        drawGl(gl, mode, first - (int)least, count, 0, 0, copies);
    }
    gl->arrays = arrays;
    gl->breaks = breaks;
    gl->program = own;
    free(given.list);
    free(shapes.list);
}

// MARK: - Corners one by one

static void playAttribute(const Word *words) { giveAttribute(words[0].i, &words[1].f); }
void giveAttribute(int slot, const float four[4]) {
    Desktop *d = desk;
    Gl *gl = d->gl;
    NOTE(playAttribute, { .i = slot }, { .f = four[0] }, { .f = four[1] }, { .f = four[2] }, { .f = four[3] });
    if (slot != PlaceSlot || !d->isBegun) {
        memcpy(gl->fixed[slot], four, 16);
        gl->fixedKinds[slot] = KindFloat;
        d->touched |= 1u << slot;
        if (slot == ColorSlot && d->fixed.followsColor) CHANGED();
        return;
    }
    if (d->cornerCount == d->cornerRoom) {
        int room = d->cornerRoom ? d->cornerRoom * 2 : 256;
        void *grown = realloc(d->corners, (size_t)room * sizeof *d->corners);
        if (!grown) FAIL(GL_OUT_OF_MEMORY);
        d->corners = grown;
        d->cornerRoom = room;
    }
    float (*to)[4] = d->corners[d->cornerCount++];
    memcpy(to, gl->fixed, sizeof *d->corners);
    memcpy(to, four, 16);
}
static void playBegin(const Word *words) { glBegin(words[0].u); }
void glBegin(GLenum mode) { SELF(); if (mode > GL_POLYGON) FAIL(GL_INVALID_ENUM); NOTE(playBegin, { .u = mode }); if (d->isBegun) FAIL(GL_INVALID_OPERATION); d->isBegun = 1; d->mode = (int)mode; d->cornerCount = 0; d->touched = 0; }
static void playEnd(const Word *words) { (void)words; glEnd(); }
void glEnd(void) {
    SELF();
    if (noteCall(playEnd, NULL, 0)) return;
    if (!d->isBegun) FAIL(GL_INVALID_OPERATION);
    d->isBegun = 0;
    if (!d->cornerCount) return;
    unsigned slots = d->touched | 1u << PlaceSlot;
    int each = 0;
    GlArrays own = { .thing = gl->arrays->thing }, *before = gl->arrays;
    for (int slot = 0; slot < ATTRIBUTES; slot++) if (slots >> slot & 1) own.arrays[slot] = (GlArray){ .isOn = 1, .size = 4, .type = GL_FLOAT, .buffer = d->corner, .offset = (size_t)each++ * 16 };
    float *to = (float *)(void *)fill(d, d->corner, &d->cornerBytes, (size_t)d->cornerCount * (size_t)each * 16);
    if (!to) return;
    for (int index = 0; index < d->cornerCount; index++) for (int slot = 0; slot < ATTRIBUTES; slot++) if (slots >> slot & 1) { memcpy(to, d->corners[index][slot], 16); to += 4; }
    for (int slot = 0; slot < ATTRIBUTES; slot++) own.arrays[slot].stride = each * 16;
    int isPlaying = d->isPlaying;
    d->isPlaying = 1;               // it is noted already
    gl->arrays = &own;
    drawSpace(d->mode, 0, d->cornerCount, 0, NULL, 1, 0);
    gl->arrays = before;
    d->isPlaying = isPlaying;
}

static void readOne(const GlArray *array, size_t number, float four[4]) {
    if (array->isHere && array->type == GL_DOUBLE) { widen((const float[]){ 0, 0, 0, 0 }, 4, four); four[3] = 1; for (int part = 0; part < array->size; part++) { double wide; memcpy(&wide, addressOf(array, number) + part * 8, 8); four[part] = (float)wide; } return; }
    Word words[4];
    GlArray own = *array;
    GlBuffer there = { .bytes = (uint8_t *)(uintptr_t)array->offset, .length = (size_t)1 << 30 };
    if (array->isHere) { own.buffer = &there; own.offset = 0; } else if (array->buffer) useBufferHere(array->buffer, 0);
    readAttribute(&own, number, words);
    for (int part = 0; part < 4; part++) four[part] = array->isWhole ? (float)words[part].i : words[part].f;
}
void glArrayElement(GLint index) {
    SELF();
    float four[4];
    for (int slot = ATTRIBUTES - 1; slot >= 0; slot--) if (gl->arrays->arrays[slot].isOn) { readOne(&gl->arrays->arrays[slot], (size_t)index, four); giveAttribute(slot, four); }     // the place comes last
}
static void noteArrays(Desktop *d, int mode, int first, int count, int type, const void *indices, int base) {
    int isDoneToo = d->isDoneToo;
    Indices given = { 0 };
    d->isDoneToo = 0;
    if (gather(d, &given, mode, first, count, type, indices, base)) {
        glBegin((GLenum)mode);
        for (size_t index = 0; index < given.count; index++) { if (given.list[index] == BREAK && type) { glEnd(); glBegin((GLenum)mode); } else glArrayElement((GLint)given.list[index]); }
        glEnd();
    }
    free(given.list);
    d->isDoneToo = isDoneToo;
}

#define GIVE(slot, x, y, z, w) do { SELF(); const float four[4] = { (float)(x), (float)(y), (float)(z), (float)(w) }; giveAttribute(slot, four); } while (0)
#define PLACES(ending, type) \
    void glVertex2##ending(type x, type y) { GIVE(PlaceSlot, x, y, 0, 1); } \
    void glVertex2##ending##v(const type *v) { GIVE(PlaceSlot, v[0], v[1], 0, 1); } \
    void glVertex3##ending(type x, type y, type z) { GIVE(PlaceSlot, x, y, z, 1); } \
    void glVertex3##ending##v(const type *v) { GIVE(PlaceSlot, v[0], v[1], v[2], 1); } \
    void glVertex4##ending(type x, type y, type z, type w) { GIVE(PlaceSlot, x, y, z, w); } \
    void glVertex4##ending##v(const type *v) { GIVE(PlaceSlot, v[0], v[1], v[2], v[3]); } \
    void glTexCoord1##ending(type s) { GIVE(TextureSlot, s, 0, 0, 1); } \
    void glTexCoord1##ending##v(const type *v) { GIVE(TextureSlot, v[0], 0, 0, 1); } \
    void glTexCoord2##ending(type s, type t) { GIVE(TextureSlot, s, t, 0, 1); } \
    void glTexCoord2##ending##v(const type *v) { GIVE(TextureSlot, v[0], v[1], 0, 1); } \
    void glTexCoord3##ending(type s, type t, type r) { GIVE(TextureSlot, s, t, r, 1); } \
    void glTexCoord3##ending##v(const type *v) { GIVE(TextureSlot, v[0], v[1], v[2], 1); } \
    void glTexCoord4##ending(type s, type t, type r, type q) { GIVE(TextureSlot, s, t, r, q); } \
    void glTexCoord4##ending##v(const type *v) { GIVE(TextureSlot, v[0], v[1], v[2], v[3]); } \
    void glMultiTexCoord1##ending(GLenum unit, type s) { giveTexture(unit, (double)s, 0, 0, 1); } \
    void glMultiTexCoord1##ending##v(GLenum unit, const type *v) { giveTexture(unit, (double)v[0], 0, 0, 1); } \
    void glMultiTexCoord2##ending(GLenum unit, type s, type t) { giveTexture(unit, (double)s, (double)t, 0, 1); } \
    void glMultiTexCoord2##ending##v(GLenum unit, const type *v) { giveTexture(unit, (double)v[0], (double)v[1], 0, 1); } \
    void glMultiTexCoord3##ending(GLenum unit, type s, type t, type r) { giveTexture(unit, (double)s, (double)t, (double)r, 1); } \
    void glMultiTexCoord3##ending##v(GLenum unit, const type *v) { giveTexture(unit, (double)v[0], (double)v[1], (double)v[2], 1); } \
    void glMultiTexCoord4##ending(GLenum unit, type s, type t, type r, type q) { giveTexture(unit, (double)s, (double)t, (double)r, (double)q); } \
    void glMultiTexCoord4##ending##v(GLenum unit, const type *v) { giveTexture(unit, (double)v[0], (double)v[1], (double)v[2], (double)v[3]); } \
    void glRect##ending(type x1, type y1, type x2, type y2) { glBegin(GL_QUADS); glVertex2##ending(x1, y1); glVertex2##ending(x2, y1); glVertex2##ending(x2, y2); glVertex2##ending(x1, y2); glEnd(); }
static void giveTexture(GLenum unit, double s, double t, double r, double q) { SELF(); if (unit < GL_TEXTURE0 || unit >= GL_TEXTURE0 + COORDINATES) FAIL(GL_INVALID_ENUM); GIVE(TextureSlot + (int)(unit - GL_TEXTURE0), s, t, r, q); }
PLACES(d, GLdouble)
PLACES(f, GLfloat)
PLACES(i, GLint)
PLACES(s, GLshort)
#define COLORS_AND(ending, type, share) \
    void glColor3##ending(type red, type green, type blue) { GIVE(ColorSlot, share(red), share(green), share(blue), 1); } \
    void glColor3##ending##v(const type *v) { GIVE(ColorSlot, share(v[0]), share(v[1]), share(v[2]), 1); } \
    void glColor4##ending(type red, type green, type blue, type alpha) { GIVE(ColorSlot, share(red), share(green), share(blue), share(alpha)); } \
    void glColor4##ending##v(const type *v) { GIVE(ColorSlot, share(v[0]), share(v[1]), share(v[2]), share(v[3])); }
#define NORMALS(ending, type, share) \
    void glNormal3##ending(type x, type y, type z) { GIVE(NormalSlot, share(x), share(y), share(z), 1); } \
    void glNormal3##ending##v(const type *v) { GIVE(NormalSlot, share(v[0]), share(v[1]), share(v[2]), 1); }
#define OTHERS(ending, type, share) \
    void glSecondaryColor3##ending(type red, type green, type blue) { GIVE(OtherColorSlot, share(red), share(green), share(blue), 1); } \
    void glSecondaryColor3##ending##v(const type *v) { GIVE(OtherColorSlot, share(v[0]), share(v[1]), share(v[2]), 1); }
#define AS_IT_IS(x) (x)
#define OF_BYTE(x) ((2.0 * (x) + 1) / 255)
#define OF_SHORT(x) ((2.0 * (x) + 1) / 65535)
#define OF_INT(x) ((2.0 * (x) + 1) / 4294967295.0)
#define OF_UBYTE(x) ((x) / 255.0)
#define OF_USHORT(x) ((x) / 65535.0)
#define OF_UINT(x) ((x) / 4294967295.0)
COLORS_AND(b, GLbyte, OF_BYTE) COLORS_AND(s, GLshort, OF_SHORT) COLORS_AND(i, GLint, OF_INT) COLORS_AND(ub, GLubyte, OF_UBYTE) COLORS_AND(us, GLushort, OF_USHORT) COLORS_AND(ui, GLuint, OF_UINT) COLORS_AND(f, GLfloat, AS_IT_IS) COLORS_AND(d, GLdouble, AS_IT_IS)
NORMALS(b, GLbyte, OF_BYTE) NORMALS(s, GLshort, OF_SHORT) NORMALS(i, GLint, OF_INT) NORMALS(f, GLfloat, AS_IT_IS) NORMALS(d, GLdouble, AS_IT_IS)
OTHERS(ub, GLubyte, OF_UBYTE) OTHERS(f, GLfloat, AS_IT_IS) OTHERS(d, GLdouble, AS_IT_IS)
void glFogCoordd(GLdouble coordinate) { GIVE(FogSlot, coordinate, 0, 0, 1); }
void glFogCoordf(GLfloat coordinate) { glFogCoordd((double)coordinate); }

// MARK: - Arrays

static int slotOf(const Desktop *d, GLenum array) { return array == GL_VERTEX_ARRAY ? PlaceSlot : array == GL_NORMAL_ARRAY ? NormalSlot : array == GL_COLOR_ARRAY ? ColorSlot : array == GL_TEXTURE_COORD_ARRAY ? TextureSlot + d->clientStage : array == GL_SECONDARY_COLOR_ARRAY ? OtherColorSlot : array == GL_FOG_COORD_ARRAY ? FogSlot : -1; }
static void turnArray(GLenum array, int isOn) { SELF(); int slot = slotOf(d, array); if (slot < 0) FAIL(GL_INVALID_ENUM); gl->arrays->arrays[slot].isOn = isOn; }
void glEnableClientState(GLenum array) { turnArray(array, 1); }
void glDisableClientState(GLenum array) { turnArray(array, 0); }
void glClientActiveTexture(GLenum unit) { SELF(); if (unit < GL_TEXTURE0 || unit >= GL_TEXTURE0 + COORDINATES) FAIL(GL_INVALID_ENUM); d->clientStage = (int)(unit - GL_TEXTURE0); }
static void point(GLenum name, int least, int size, GLenum type, int isNormal, GLsizei stride, const void *pointer) {
    SELF();
    if (size < least || size > 4 || stride < 0) FAIL(GL_INVALID_VALUE);
    if (!(type >= GL_BYTE && type <= GL_FLOAT) && type != GL_DOUBLE && type != GL_HALF_FLOAT) FAIL(GL_INVALID_ENUM);
    if (type == GL_DOUBLE && gl->arrayBuffer) FAIL(GL_INVALID_ENUM);        // only from memory
    GlArray *array = &gl->arrays->arrays[slotOf(d, name)];
    *array = (GlArray){ .isOn = array->isOn, .size = size, .type = (int)type, .isNormal = isNormal && type != GL_FLOAT && type != GL_DOUBLE && type != GL_HALF_FLOAT, .stride = stride, .offset = (size_t)(uintptr_t)pointer, .buffer = gl->arrayBuffer, .isHere = !gl->arrayBuffer && pointer };
}
void glVertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) { point(GL_VERTEX_ARRAY, 2, size, type, 0, stride, pointer); }
void glNormalPointer(GLenum type, GLsizei stride, const void *pointer) { point(GL_NORMAL_ARRAY, 3, 3, type, 1, stride, pointer); }
void glColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) { point(GL_COLOR_ARRAY, 3, size, type, 1, stride, pointer); }
void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) { point(GL_TEXTURE_COORD_ARRAY, 1, size, type, 0, stride, pointer); }
void glSecondaryColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer) { point(GL_SECONDARY_COLOR_ARRAY, 3, size, type, 1, stride, pointer); }
void glFogCoordPointer(GLenum type, GLsizei stride, const void *pointer) { point(GL_FOG_COORD_ARRAY, 1, 1, type, 0, stride, pointer); }
void glMultiDrawArrays(GLenum mode, const GLint *firsts, const GLsizei *counts, GLsizei count) { for (GLsizei index = 0; index < count; index++) glDrawArrays(mode, firsts[index], counts[index]); }
void glMultiDrawElements(GLenum mode, const GLsizei *counts, GLenum type, const void *const *indices, GLsizei count) { for (GLsizei index = 0; index < count; index++) glDrawElements(mode, counts[index], type, indices[index]); }
void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base) { SELF(); if (!type) FAIL(GL_INVALID_ENUM); drawSpace((int)mode, 0, count, (int)type, indices, 1, base); }
void glPrimitiveRestartIndex(GLuint index) { SELF(); d->breakIndex = index; }

// MARK: - What OpenGL ES has in another way

void glClearDepth(GLdouble depth) { glClearDepthf((float)depth); }
void glDepthRange(GLdouble near, GLdouble far) { SELF(); glDepthRangef((float)near, (float)far); CHANGED(); }
void glDrawBuffer(GLenum buffer) {
    SELF();
    if (gl->drawn ? buffer != GL_NONE && (buffer < GL_COLOR_ATTACHMENT0 || buffer >= GL_COLOR_ATTACHMENT0 + COLORS) : buffer != GL_NONE && (buffer < GL_FRONT_LEFT || buffer > GL_FRONT_AND_BACK)) FAIL(GL_INVALID_ENUM);
    if (!gl->drawn) { gl->ownDraw = buffer != GL_NONE; return; }      // there is only one picture
    for (int index = 0; index < COLORS; index++) gl->drawn->draws[index] = -1;
    if (buffer != GL_NONE) gl->drawn->draws[0] = (int)(buffer - GL_COLOR_ATTACHMENT0);
}
void glBindFragDataLocation(GLuint program, GLuint color, const GLchar *name) { SELF(); (void)program; (void)name; if (color) FAIL(GL_INVALID_OPERATION); }
void *glMapBuffer(GLenum target, GLenum access) {
    SELF(NULL);
    GLint size = 0;
    if (access != GL_READ_ONLY && access != GL_WRITE_ONLY && access != GL_READ_WRITE) { glFail(gl, GL_INVALID_ENUM); return NULL; }
    glGetBufferParameteriv(target, GL_BUFFER_SIZE, &size);
    return size ? glMapBufferRange(target, 0, size, access == GL_READ_ONLY ? GL_MAP_READ_BIT : access == GL_WRITE_ONLY ? GL_MAP_WRITE_BIT : GL_MAP_READ_BIT | GL_MAP_WRITE_BIT) : NULL;
}
void glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void *data) { SELF(); if (!size) return; const void *from = glMapBufferRange(target, offset, size, GL_MAP_READ_BIT); if (from) { memcpy(data, from, (size_t)size); glUnmapBuffer(target); } }

static const Plane *levelAt(Gl *gl, GLenum target, GLint level, GlTexture **texture) { // NULL: it is a mistake, and said
    GlTexture **place = textureFor(gl, (int)target);
    if (!place) { glFail(gl, GL_INVALID_ENUM); return NULL; }
    if (level < 0 || level >= LEVELS) { glFail(gl, GL_INVALID_VALUE); return NULL; }
    *texture = *place;
    return *place ? &(*place)->levels[faceFor((int)target)][level] : NULL;
}
void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum name, GLint *value) {
    SELF();
    GlTexture *texture;
    const Plane *plane = levelAt(gl, target, level, &texture);
    if (!plane) return;
    switch (name) {
    case GL_TEXTURE_WIDTH: *value = plane->width; break;
    case GL_TEXTURE_HEIGHT: *value = plane->height; break;
    case GL_TEXTURE_DEPTH: *value = plane->depth; break;
    case GL_TEXTURE_INTERNAL_FORMAT: *value = plane->format; break;
    default: FAIL(GL_INVALID_ENUM);
    }
}
void glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, void *pixels) { // as from a framebuffer with that in it
    SELF();
    GlTexture *texture = NULL;
    const Plane *plane = levelAt(gl, target, level, &texture);
    if (!plane || !plane->data) return;
    if (packedExtension(plane->format) || plane->store == StoreDepth) FAIL(GL_INVALID_OPERATION);
    GlFramebuffer own = { .thing = { .kind = ThingFramebuffer }, .colors = { { .texture = texture, .level = level, .face = faceFor((int)target) } } }, *before = gl->read;
    gl->read = &own;
    glReadPixels(0, 0, plane->width, plane->height, format, type, pixels);
    gl->read = before;
}

int insideFor(int inside) {
    switch (inside) {
    case 1: case GL_LUMINANCE4: case GL_LUMINANCE8: case GL_LUMINANCE16: case 0x8041: return GL_LUMINANCE;
    case 2: case GL_LUMINANCE4_ALPHA4: case GL_LUMINANCE8_ALPHA8: case 0x8044: case 0x8046: case 0x8047: case 0x8048: return GL_LUMINANCE_ALPHA;
    case GL_ALPHA4: case GL_ALPHA8: case 0x803D: case 0x803E: return GL_ALPHA;
    case 3: case GL_R3_G3_B2: case GL_RGB4: case GL_RGB5: case GL_RGB10: case GL_RGB12: case GL_RGB16: case GL_COMPRESSED_RGB: return GL_RGB8;
    case 4: case GL_RGBA2: case GL_RGBA12: case GL_RGBA16: case GL_COMPRESSED_RGBA: return GL_RGBA8;
    case GL_SRGB: return GL_SRGB8;
    case GL_SRGB_ALPHA: return GL_SRGB8_ALPHA8;
    case GL_DEPTH_COMPONENT32: return GL_DEPTH_COMPONENT24;
    default: return inside;
    }
}
int isOrdered(int format, int type) { return ((format == GL_BGRA || format == GL_BGR) && type == GL_UNSIGNED_BYTE) || ((format == GL_BGRA || format == GL_RGBA) && (type == GL_UNSIGNED_INT_8_8_8_8 || type == GL_UNSIGNED_INT_8_8_8_8_REV)) || (format == GL_BGRA && type == GL_UNSIGNED_SHORT_1_5_5_5_REV); }
static size_t orderedSize(int format, int type) { return format == GL_BGR ? 3 : type == GL_UNSIGNED_SHORT_1_5_5_5_REV ? 2 : 4; }
uint8_t *orderedPixels(const Gl *gl, int format, int type, int width, int height, int depth, const uint8_t *bytes, size_t length) {
    size_t size = orderedSize(format, type), align = (size_t)gl->unpackAlignment, row = ((size_t)(gl->unpackRow ? gl->unpackRow : width) * size + align - 1) / align * align, rows = (size_t)(gl->unpackHeight ? gl->unpackHeight : height);
    size_t start = ((size_t)gl->unpackSkip[2] * rows + (size_t)gl->unpackSkip[1]) * row + (size_t)gl->unpackSkip[0] * size;
    if (!isOrdered(format, type) || width < 1 || height < 1 || depth < 1 || start + ((size_t)(depth - 1) * rows + (size_t)height - 1) * row + (size_t)width * size > length) return NULL;
    uint8_t *made = malloc((size_t)width * (size_t)height * (size_t)depth * 4), *to = made;
    if (!made) return NULL;
    for (int layer = 0; layer < depth; layer++) for (int line = 0; line < height; line++) {
        const uint8_t *from = bytes + start + ((size_t)layer * rows + (size_t)line) * row;
        for (int column = 0; column < width; column++, from += size, to += 4) {
            uint8_t four[4] = { from[0], from[1], size > 2 ? from[2] : 0, size > 3 ? from[3] : 255 };
            uint32_t word;
            uint16_t two;
            if (size == 2) { memcpy(&two, from, 2); four[0] = (uint8_t)((two & 31) * 255 / 31); four[1] = (uint8_t)((two >> 5 & 31) * 255 / 31); four[2] = (uint8_t)((two >> 10 & 31) * 255 / 31); four[3] = two >> 15 ? 255 : 0; }
            else if (type != GL_UNSIGNED_BYTE) { memcpy(&word, from, 4); for (int part = 0; part < 4; part++) four[part] = (uint8_t)(word >> 8 * (type == GL_UNSIGNED_INT_8_8_8_8 ? 3 - part : part)); }
            to[0] = four[format == GL_RGBA ? 0 : 2]; to[1] = four[1]; to[2] = four[format == GL_RGBA ? 2 : 0]; to[3] = four[3];
        }
    }
    return made;
}
void placeOrdered(const Gl *gl, int format, int type, int width, int height, const uint8_t *from, uint8_t *to) {
    size_t size = orderedSize(format, type), align = (size_t)gl->packAlignment, row = ((size_t)(gl->packRow ? gl->packRow : width) * size + align - 1) / align * align;
    to += (size_t)gl->packSkip[1] * row + (size_t)gl->packSkip[0] * size;
    for (int line = 0; line < height; line++) for (int column = 0; column < width; column++, from += 4) {
        const uint8_t four[4] = { from[format == GL_RGBA ? 0 : 2], from[1], from[format == GL_RGBA ? 2 : 0], from[3] };
        uint8_t *place = to + (size_t)line * row + (size_t)column * size;
        uint32_t word = 0;
        if (size == 2) { uint16_t two = (uint16_t)(four[0] >> 3 | four[1] >> 3 << 5 | four[2] >> 3 << 10 | four[3] >> 7 << 15); memcpy(place, &two, 2); continue; }
        if (type == GL_UNSIGNED_BYTE) { memcpy(place, four, size); continue; }
        for (int part = 0; part < 4; part++) word |= (uint32_t)four[part] << 8 * (type == GL_UNSIGNED_INT_8_8_8_8 ? 3 - part : part);
        memcpy(place, &word, 4);
    }
}

// MARK: - The functions beside it (glu.h)

void gluPerspective(GLdouble angle, GLdouble ratio, GLdouble near, GLdouble far) { double high = near * tan(angle * 3.14159265358979323846 / 360); glFrustum(-high * ratio, high * ratio, -high, high, near, far); }
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top) { glOrtho(left, right, bottom, top, -1, 1); }
static void unit(double v[3]) { double length = sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); for (int axis = 0; axis < 3 && length > 0; axis++) v[axis] /= length; }
static void across(const double a[3], const double b[3], double to[3]) { for (int axis = 0; axis < 3; axis++) to[axis] = a[(axis + 1) % 3] * b[(axis + 2) % 3] - a[(axis + 2) % 3] * b[(axis + 1) % 3]; }
void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ, GLdouble toX, GLdouble toY, GLdouble toZ, GLdouble upX, GLdouble upY, GLdouble upZ) {
    double way[3] = { toX - eyeX, toY - eyeY, toZ - eyeZ }, up[3] = { upX, upY, upZ }, side[3];
    unit(way);
    across(way, up, side);
    unit(side);
    across(side, way, up);
    multiplyBy((double[16]){ side[0], up[0], -way[0], 0, side[1], up[1], -way[1], 0, side[2], up[2], -way[2], 0, 0, 0, 0, 1 });
    glTranslated(-eyeX, -eyeY, -eyeZ);
}
static void through(const GLdouble *matrix, const double from[4], double to[4]) { for (int row = 0; row < 4; row++) to[row] = matrix[row] * from[0] + matrix[4 + row] * from[1] + matrix[8 + row] * from[2] + matrix[12 + row] * from[3]; }
GLint gluProject(GLdouble x, GLdouble y, GLdouble z, const GLdouble *modelview, const GLdouble *projection, const GLint *viewport, GLdouble *windowX, GLdouble *windowY, GLdouble *windowZ) {
    double own[4] = { x, y, z, 1 }, seen[4];
    through(modelview, own, seen);
    through(projection, seen, own);
    if (own[3] == 0) return 0;
    *windowX = viewport[0] + viewport[2] * (own[0] / own[3] + 1) / 2;
    *windowY = viewport[1] + viewport[3] * (own[1] / own[3] + 1) / 2;
    *windowZ = (own[2] / own[3] + 1) / 2;
    return 1;
}
GLint gluUnProject(GLdouble windowX, GLdouble windowY, GLdouble windowZ, const GLdouble *modelview, const GLdouble *projection, const GLint *viewport, GLdouble *x, GLdouble *y, GLdouble *z) {
    double both[16], back[16], own[4] = { (windowX - viewport[0]) / viewport[2] * 2 - 1, (windowY - viewport[1]) / viewport[3] * 2 - 1, windowZ * 2 - 1, 1 }, there[4];
    for (int column = 0; column < 4; column++) through(projection, modelview + column * 4, both + column * 4);
    if (!invert(both, back)) return 0;
    through(back, own, there);
    if (there[3] == 0) return 0;
    *x = there[0] / there[3]; *y = there[1] / there[3]; *z = there[2] / there[3];
    return 1;
}
GLint gluBuild2DMipmaps(GLenum target, GLint inside, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels) {
    SELF(GL_INVALID_OPERATION);
    int before = gl->error;
    gl->error = 0;
    glTexImage2D(target, 0, inside, width, height, 0, format, type, pixels);
    if (!gl->error) glGenerateMipmap(target);
    int made = gl->error;
    if (before) gl->error = before;
    return made;
}
const GLubyte *gluErrorString(GLenum error) {
    switch (error) {
    case GL_NO_ERROR: return (const GLubyte *)"no error";
    case GL_INVALID_ENUM: return (const GLubyte *)"invalid enumerant";
    case GL_INVALID_VALUE: return (const GLubyte *)"invalid value";
    case GL_INVALID_OPERATION: return (const GLubyte *)"invalid operation";
    case GL_STACK_OVERFLOW: return (const GLubyte *)"stack overflow";
    case GL_STACK_UNDERFLOW: return (const GLubyte *)"stack underflow";
    case GL_OUT_OF_MEMORY: return (const GLubyte *)"out of memory";
    case GL_INVALID_FRAMEBUFFER_OPERATION: return (const GLubyte *)"invalid framebuffer operation";
    default: return (const GLubyte *)"unknown error";
    }
}
