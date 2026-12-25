// Desktop OpenGL (X51/Space/include/GL): draws one scene after another and says what colors are in it. What Apple's OpenGL
// on a Mac says to this is in desktop.txt (Tests/opengl.sh makes that); programs of X51 have to say nearly the same.
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef USES_APPLE
#include <OpenGL/OpenGL.h>
#include <OpenGL/gl.h>
#include <OpenGL/glext.h>
#include <OpenGL/glu.h>
void glGenVertexArrays(GLsizei count, GLuint *names);
void glBindVertexArray(GLuint name);
void glDrawArraysInstanced(GLenum mode, GLint first, GLsizei count, GLsizei copies);
void glVertexAttribDivisor(GLuint index, GLuint divisor);
void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base);
void glPrimitiveRestartIndex(GLuint index);
#define GL_PRIMITIVE_RESTART 0x8F9D
#define GL_RED 0x1903
#else
#include "Space.h"
#include <GL/glu.h>
#endif

#define SIDE 64

static void say(const char *name) { // eight times eight pixels of it
    unsigned char pixels[SIDE * SIDE][4];
    glPixelStorei(GL_PACK_ALIGNMENT, 4);
    glReadPixels(0, 0, SIDE, SIDE, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    printf("%s:", name);
    for (int y = 0; y < 8; y++) for (int x = 0; x < 8; x++) { const unsigned char *one = pixels[(y * 8 + 4) * SIDE + x * 8 + 4]; printf(" %02x%02x%02x", one[0], one[1], one[2]); }
    printf("\n");
}
static void number(const char *name, double value) { printf("%s = %g\n", name, floor(value * 1000 + 0.5) / 1000); }
static void failed(const char *name) { printf("%s gives 0x%x\n", name, (unsigned)glGetError()); }

static void begin(void) { // everything as it was at the start
    static const GLenum switches[] = { GL_LIGHTING, GL_FOG, GL_TEXTURE_2D, GL_TEXTURE_CUBE_MAP, GL_TEXTURE_3D, GL_ALPHA_TEST, GL_BLEND, GL_DEPTH_TEST, GL_CULL_FACE, GL_NORMALIZE, GL_RESCALE_NORMAL, GL_COLOR_MATERIAL, GL_CLIP_PLANE0, GL_CLIP_PLANE4, GL_TEXTURE_GEN_S, GL_TEXTURE_GEN_T, GL_TEXTURE_GEN_R, GL_SCISSOR_TEST, GL_LIGHT0, GL_LIGHT1, GL_LIGHT2 };
    for (size_t index = 0; index < sizeof switches / sizeof switches[0]; index++) glDisable(switches[index]);
    static const float zero[4] = { 0, 0, 0, 1 }, some[4] = { 0.2f, 0.2f, 0.2f, 1 }, more[4] = { 0.8f, 0.8f, 0.8f, 1 }, white[4] = { 1, 1, 1, 1 }, front[4] = { 0, 0, 1, 0 };
    glMaterialfv(GL_FRONT_AND_BACK, GL_AMBIENT, some); glMaterialfv(GL_FRONT_AND_BACK, GL_DIFFUSE, more); glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, zero); glMaterialfv(GL_FRONT_AND_BACK, GL_EMISSION, zero); glMaterialf(GL_FRONT_AND_BACK, GL_SHININESS, 0);
    glLightModelfv(GL_LIGHT_MODEL_AMBIENT, some); glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 0); glLightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, 0);
    glMatrixMode(GL_TEXTURE); glLoadIdentity(); glMatrixMode(GL_PROJECTION); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    for (int index = 0; index < 3; index++) { GLenum light = GL_LIGHT0 + index; glLightfv(light, GL_AMBIENT, zero); glLightfv(light, GL_DIFFUSE, white); glLightfv(light, GL_SPECULAR, white); glLightfv(light, GL_POSITION, front); glLightf(light, GL_SPOT_CUTOFF, 180); glLightf(light, GL_SPOT_EXPONENT, 0); glLightf(light, GL_CONSTANT_ATTENUATION, 1); glLightf(light, GL_LINEAR_ATTENUATION, 0); glLightf(light, GL_QUADRATIC_ATTENUATION, 0); }
    glShadeModel(GL_SMOOTH); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL); glPointSize(1); glColor3f(1, 1, 1); glNormal3f(0, 0, 1); glTexCoord2f(0, 0); glUseProgram(0);
    glViewport(0, 0, SIDE, SIDE); glClearColor(0.1f, 0.2f, 0.3f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

// A ball, whose corners go into whatever is open.
static void ball(double radius, int rounds) {
    for (int high = 0; high < rounds; high++) {
        glBegin(GL_QUAD_STRIP);
        for (int turn = 0; turn <= rounds; turn++) for (int next = 1; next >= 0; next--) {
            double a = 3.14159265358979 * (high + next) / rounds, b = 6.28318530717959 * turn / rounds, x = sin(a) * cos(b), y = cos(a), z = -sin(a) * sin(b);
            glNormal3d(x, y, z); glTexCoord2d((double)turn / rounds, (double)(high + next) / rounds); glVertex3d(x * radius, y * radius, z * radius);
        }
        glEnd();
    }
}

static void shapes(void) {
    static const struct { const char *name; GLenum mode; int count; float places[8][2]; } all[] = {
        { "triangles", GL_TRIANGLES, 6, { { -0.9f, -0.9f }, { 0, -0.9f }, { -0.9f, 0.7f }, { 0.1f, -0.3f }, { 0.9f, 0 }, { 0.2f, 0.9f } } }, { "a strip", GL_TRIANGLE_STRIP, 6, { { -0.9f, -0.9f }, { -0.8f, 0.8f }, { -0.1f, -0.7f }, { 0.1f, 0.9f }, { 0.8f, -0.9f }, { 0.9f, 0.7f } } },
        { "a fan", GL_TRIANGLE_FAN, 6, { { 0, 0 }, { 0.9f, 0 }, { 0.5f, 0.9f }, { -0.7f, 0.7f }, { -0.9f, -0.5f }, { 0.1f, -0.9f } } }, { "quads", GL_QUADS, 8, { { -0.9f, -0.9f }, { -0.1f, -0.8f }, { -0.2f, 0.9f }, { -0.9f, 0.6f }, { 0.1f, -0.6f }, { 0.9f, -0.9f }, { 0.8f, 0.8f }, { 0, 0.4f } } },
        { "a strip of quads", GL_QUAD_STRIP, 8, { { -0.9f, 0.8f }, { -0.9f, -0.9f }, { -0.3f, 0.9f }, { -0.2f, -0.7f }, { 0.3f, 0.6f }, { 0.4f, -0.9f }, { 0.9f, 0.9f }, { 0.9f, -0.6f } } }, { "a polygon", GL_POLYGON, 6, { { -0.4f, -0.9f }, { 0.5f, -0.9f }, { 0.9f, 0 }, { 0.4f, 0.9f }, { -0.5f, 0.8f }, { -0.9f, -0.1f } } } };
    for (size_t which = 0; which < sizeof all / sizeof all[0]; which++) for (int isFlat = 0; isFlat < 2; isFlat++) {
        begin(); glShadeModel(isFlat ? GL_FLAT : GL_SMOOTH); glBegin(all[which].mode);
        for (int index = 0; index < all[which].count; index++) { glColor3ub((GLubyte)(index * 36), (GLubyte)(255 - index * 30), (GLubyte)(index * 97 % 256)); glVertex2fv(all[which].places[index]); }
        glEnd(); char name[60]; snprintf(name, sizeof name, "%s%s", all[which].name, isFlat ? ", flat" : ""); say(name);
    }
    begin(); glColor3f(1, 1, 0); glRectf(-0.5f, -0.5f, 0.6f, 0.3f); glColor4us(0, 65535, 32768, 65535); glRecti(-1, -1, 0, 0); say("rectangles");
    begin(); glPointSize(16); glBegin(GL_POINTS); glColor3f(1, 0, 0); glVertex2f(-0.5f, -0.5f); glColor3f(0, 1, 0); glVertex3s(0, 0, 0); glEnd(); say("points");
    begin(); glPolygonMode(GL_FRONT_AND_BACK, GL_LINE); glLineWidth(6); glBegin(GL_QUADS); glVertex2f(-0.6f, -0.6f); glVertex2f(0.65f, -0.6f); glVertex2f(0.65f, 0.65f); glVertex2f(-0.6f, 0.65f); glEnd(); glLineWidth(1); say("edges of a quad");
    begin(); glEnable(GL_CULL_FACE); glColor3f(1, 0, 0); glBegin(GL_QUADS); glVertex2f(-1, -1); glVertex2f(0, -1); glVertex2f(0, 1); glVertex2f(-1, 1); glColor3f(0, 1, 0); glVertex2f(0, -1); glVertex2f(0, 1); glVertex2f(1, 1); glVertex2f(1, -1); glEnd(); say("one from behind"); failed("shapes");
}

static void matrices(void) {
    begin(); glMatrixMode(GL_PROJECTION); gluPerspective(50, 1.2, 1, 20); glMatrixMode(GL_MODELVIEW); gluLookAt(2, 3, 5, 0, 0, 0, 0, 1, 0.1); glEnable(GL_DEPTH_TEST);
    for (int turn = 0; turn < 4; turn++) { glPushMatrix(); glRotatef(turn * 90.0f + 20, 0.2f, 1, 0.1f); glTranslated(1.1, 0, 0); glScalef(0.5f, 1.5f, 0.6f); glColor3f(turn & 1, turn >> 1, 0.5f); glRectf(-1, -1, 1, 1); glPopMatrix(); } say("things around");
    double model[16], projection[16], x, y, z; float own[16]; GLint viewport[4]; glGetDoublev(GL_MODELVIEW_MATRIX, model); glGetDoublev(GL_PROJECTION_MATRIX, projection); glGetIntegerv(GL_VIEWPORT, viewport); glGetFloatv(GL_MODELVIEW_MATRIX, own);
    for (int index = 0; index < 16; index += 3) { number("model", model[index]); number("the same", (double)own[index]); number("projection", projection[index]); }
    gluProject(0.5, -0.3, 0.2, model, projection, viewport, &x, &y, &z); number("seen x", x); number("seen y", y); number("seen z", z); gluUnProject(x, y, z, model, projection, viewport, &x, &y, &z); number("back x", x); number("back y", y); number("back z", z);
    GLint value; glGetIntegerv(GL_MODELVIEW_STACK_DEPTH, &value); number("depth", value); glMatrixMode(GL_PROJECTION); glPopMatrix(); failed("one too few"); glMatrixMode(0x1234); failed("no such matrix"); glGetIntegerv(GL_MATRIX_MODE, &value); number("mode", value);
    begin(); glMatrixMode(GL_PROJECTION); glOrtho(0, 64, 64, 0, -1, 1); glMatrixMode(GL_MODELVIEW); static const float turned[16] = { 1, 0, 0, 10, 0, 1, 0, 20, 0, 0, 1, 0, 0, 0, 0, 1 }; glMultTransposeMatrixf(turned); glRecti(0, 0, 30, 20); say("from the top");
}

static void lights(void) {
    static const float red[4] = { 1, 0.2f, 0.1f, 1 }, blue[4] = { 0.1f, 0.3f, 1, 1 }, some[4] = { 0.3f, 0.3f, 0.1f, 1 }, white[4] = { 1, 1, 1, 1 }, side[4] = { 1, 1, 1, 0 }, near[4] = { 0.5f, 0.8f, 1.5f, 1 }, way[3] = { -0.4f, -0.6f, -1 };
    for (int which = 0; which < 12; which++) {
        static const char *const names[] = { "a light", "with a shine", "from nearby", "as a spot", "near eyes", "two lights", "scaled, normalized", "scaled, rescaled", "scaled as it is", "color as material", "color as shine", "flat" };
        begin(); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glEnable(GL_DEPTH_TEST); glMatrixMode(GL_PROJECTION); gluPerspective(60, 1, 0.5, 10); glMatrixMode(GL_MODELVIEW); glTranslatef(0, 0, -2);
        glLightfv(GL_LIGHT0, GL_POSITION, which == 2 || which == 3 ? near : side); glLightfv(GL_LIGHT0, GL_AMBIENT, some); glMaterialfv(GL_FRONT, GL_AMBIENT_AND_DIFFUSE, red); glRotatef(20, 1, 1, 0);
        if (which == 1 || which == 4 || which == 5) { glMaterialfv(GL_FRONT_AND_BACK, GL_SPECULAR, white); glMateriali(GL_FRONT, GL_SHININESS, 12); }
        if (which == 2) { glLightf(GL_LIGHT0, GL_LINEAR_ATTENUATION, 0.4f); glLightf(GL_LIGHT0, GL_QUADRATIC_ATTENUATION, 0.3f); }
        if (which == 3) { glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 30); glLightf(GL_LIGHT0, GL_SPOT_EXPONENT, 5); glLightfv(GL_LIGHT0, GL_SPOT_DIRECTION, way); }
        if (which == 4) glLightModeli(GL_LIGHT_MODEL_LOCAL_VIEWER, 1);
        if (which == 5) { static const float other[4] = { -2, 0.5f, 0.3f, 0 }; glEnable(GL_LIGHT2); glLightfv(GL_LIGHT2, GL_DIFFUSE, blue); glLightfv(GL_LIGHT2, GL_SPECULAR, blue); glLightfv(GL_LIGHT2, GL_POSITION, other); glMaterialfv(GL_FRONT, GL_EMISSION, some); }
        if (which >= 6 && which <= 8) { glScalef(0.5f, 0.5f, 0.5f); if (which == 6) glEnable(GL_NORMALIZE); if (which == 7) glEnable(GL_RESCALE_NORMAL); }
        if (which == 9) { glEnable(GL_COLOR_MATERIAL); glColor3f(0.2f, 1, 0.4f); }
        if (which == 10) { glColorMaterial(GL_FRONT, GL_SPECULAR); glEnable(GL_COLOR_MATERIAL); glMaterialf(GL_FRONT, GL_SHININESS, 4); glColor3f(1, 1, 0); }
        if (which == 11) glShadeModel(GL_FLAT);
        ball(which >= 6 && which <= 8 ? 1.8 : 0.9, which == 11 ? 6 : 40); say(names[which]); glDisable(GL_COLOR_MATERIAL); glColorMaterial(GL_FRONT_AND_BACK, GL_AMBIENT_AND_DIFFUSE);
    }
    begin(); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glLightModeli(GL_LIGHT_MODEL_TWO_SIDE, 1); glMaterialfv(GL_FRONT, GL_DIFFUSE, red); glMaterialfv(GL_BACK, GL_DIFFUSE, blue); glNormal3f(0, 0.3f, 0.9f); glRectf(-1, -1, 0, 1); glNormal3f(0, 0.3f, -0.9f); glRectf(1, -1, 0, 1); say("both sides");
    float got[4]; glGetLightfv(GL_LIGHT0, GL_POSITION, got); number("a position", (double)got[2]); glGetMaterialfv(GL_BACK, GL_DIFFUSE, got); number("a material", (double)got[1]); glLightf(GL_LIGHT0, GL_SPOT_CUTOFF, 100); failed("too wide"); glMaterialf(GL_FRONT, GL_SHININESS, 200); failed("too shiny"); glEnable(GL_LIGHT0 + 7); failed("the last light"); glDisable(GL_LIGHT0 + 7);
    // A color that a material follows stays when it does not any more.
    begin(); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glEnable(GL_COLOR_MATERIAL); glColor3f(0, 1, 1); glDisable(GL_COLOR_MATERIAL); glColor3f(1, 0, 0); glRectf(-1, -1, 1, 0); glEnable(GL_COLOR_MATERIAL); glBegin(GL_QUADS); glColor3f(1, 0, 0); glVertex2f(-1, 0); glColor3f(0, 1, 0); glVertex2f(1, 0); glColor3f(0, 0, 1); glVertex2f(1, 1); glVertex2f(-1, 1); glEnd(); say("what was followed"); failed("lights");
}

static void fogs(void) {
    static const float color[4] = { 0.9f, 0.5f, 0.1f, 1 }; static const GLint kinds[] = { GL_LINEAR, GL_EXP, GL_EXP2 }; static const char *const names[] = { "fog in a line", "fog", "thick fog" };
    for (int which = 0; which < 3; which++) { begin(); glEnable(GL_FOG); glFogfv(GL_FOG_COLOR, color); glFogi(GL_FOG_MODE, kinds[which]); glFogf(GL_FOG_START, 1); glFogf(GL_FOG_END, 6); glFogf(GL_FOG_DENSITY, 0.3f); glMatrixMode(GL_PROJECTION); gluPerspective(70, 1, 0.5, 20); glMatrixMode(GL_MODELVIEW); glColor3f(0, 0.4f, 0.8f); glBegin(GL_QUADS); glVertex3f(-3, -1, -1); glVertex3f(3, -1, -1); glVertex3f(3, 3, -9); glVertex3f(-3, 3, -9); glEnd(); say(names[which]); }
}

static GLuint picture(GLint inside, GLenum format) { // four times four, bound, smooth
    static unsigned char pixels[16 * 4];
    GLuint name; int count = format == GL_RGBA ? 4 : format == GL_RGB ? 3 : format == GL_LUMINANCE_ALPHA ? 2 : 1;
    for (int index = 0; index < 16; index++) for (int part = 0; part < count; part++) pixels[index * count + part] = (unsigned char)((index * 53 + part * 91 + index / 4 * 17) % 256);
    glGenTextures(1, &name); glBindTexture(GL_TEXTURE_2D, name); glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glTexImage2D(GL_TEXTURE_2D, 0, inside, 4, 4, 0, format, GL_UNSIGNED_BYTE, pixels); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return name;
}
static void sheet(void) { glBegin(GL_QUADS); glTexCoord2f(0, 0); glVertex2f(-1, -1); glTexCoord2f(1, 0); glVertex2f(1, -1); glTexCoord2f(1, 1); glVertex2f(1, 1); glTexCoord2f(0, 1); glVertex2f(-1, 1); glEnd(); }

static void textures(void) {
    static const struct { const char *name; GLint inside; GLenum format; } kinds[] = { { "rgb", 3, GL_RGB }, { "rgba", 4, GL_RGBA }, { "light", GL_LUMINANCE8, GL_LUMINANCE }, { "light and alpha", GL_LUMINANCE_ALPHA, GL_LUMINANCE_ALPHA }, { "alpha", GL_ALPHA8, GL_ALPHA } };
    static const struct { const char *name; GLint how; } hows[] = { { "times", GL_MODULATE }, { "in place", GL_REPLACE }, { "blended", GL_BLEND }, { "added", GL_ADD }, { "laid on", GL_DECAL } };
    static const float other[4] = { 1, 0.5f, 0, 1 };
    for (int kind = 0; kind < 5; kind++) for (int how = 0; how < (kind < 2 ? 5 : 4); how++) {
        begin(); GLuint texture = picture(kinds[kind].inside, kinds[kind].format); glEnable(GL_TEXTURE_2D); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, hows[how].how); glTexEnvfv(GL_TEXTURE_ENV, GL_TEXTURE_ENV_COLOR, other); glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glColor4f(0.3f, 0.6f, 0.9f, 0.8f); sheet();
        char name[60]; snprintf(name, sizeof name, "%s %s", kinds[kind].name, hows[how].name); say(name); glDeleteTextures(1, &texture);
    }
    begin(); GLuint texture = picture(GL_RGBA, GL_RGBA); glEnable(GL_TEXTURE_2D); glEnable(GL_ALPHA_TEST); static const GLenum tests[] = { GL_GREATER, GL_LEQUAL, GL_NEVER }; for (int which = 0; which < 3; which++) { glClear(GL_COLOR_BUFFER_BIT); glAlphaFunc(tests[which], 0.5f); sheet(); say("an alpha test"); } glDisable(GL_ALPHA_TEST);
    begin(); glEnable(GL_TEXTURE_2D); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glMatrixMode(GL_TEXTURE); glScalef(2, 2, 1); glRotatef(30, 0, 0, 1); glTranslatef(0.1f, 0, 0); sheet(); say("a turned texture"); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_REPEAT);
    begin(); glEnable(GL_TEXTURE_2D); glBegin(GL_QUADS); glTexCoord4f(0, 0, 0, 1); glVertex2f(-1, -1); glTexCoord4f(2, 0, 0, 2); glVertex2f(1, -1); glTexCoord4f(2, 2, 0, 2); glVertex2f(1, 1); glTexCoord4f(0, 1, 0, 1); glVertex2f(-1, 1); glEnd(); say("a divided one");
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR); begin(); glEnable(GL_TEXTURE_2D); glColor3f(1, 0, 1); sheet(); say("one that is not whole"); glDeleteTextures(1, &texture);

    static const char *const names[] = { "made of the place", "made of what is seen", "made like a ball" }; static const GLint ways[] = { GL_OBJECT_LINEAR, GL_EYE_LINEAR, GL_SPHERE_MAP };
    texture = picture(GL_RGB, GL_RGB); static const float planes[2][4] = { { 0.7f, 0.2f, 0, 0.3f }, { 0, 0.5f, 0.4f, 0.1f } };
    for (int which = 0; which < 3; which++) { begin(); glEnable(GL_TEXTURE_2D); glEnable(GL_DEPTH_TEST); glMatrixMode(GL_PROJECTION); gluPerspective(60, 1, 0.5, 10); glMatrixMode(GL_MODELVIEW); glTranslatef(0, 0, -2.2f); glRotatef(25, 1, 0, 0); for (int axis = 0; axis < 2; axis++) { glTexGeni(GL_S + axis, GL_TEXTURE_GEN_MODE, ways[which]); if (which < 2) glTexGenfv(GL_S + axis, which ? GL_EYE_PLANE : GL_OBJECT_PLANE, planes[axis]); glEnable(GL_TEXTURE_GEN_S + axis); } glRotatef(40, 0, 1, 0); ball(1, 48); say(names[which]); }

    // Two textures one after the other, a cube, and a deep one.
    begin(); glEnable(GL_TEXTURE_2D); glActiveTexture(GL_TEXTURE1); GLuint second = picture(GL_LUMINANCE, GL_LUMINANCE); glEnable(GL_TEXTURE_2D); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_ADD); glBegin(GL_QUADS); static const float around[4][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 } }; for (int corner = 0; corner < 4; corner++) { glMultiTexCoord2f(GL_TEXTURE0, around[corner][0], around[corner][1]); glMultiTexCoord2f(GL_TEXTURE1, around[corner][1] / 2, around[corner][0] / 2); glVertex2fv(around[corner]); } glEnd(); say("two textures"); glDisable(GL_TEXTURE_2D); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE); glActiveTexture(GL_TEXTURE0); glDeleteTextures(1, &second); glDeleteTextures(1, &texture);
    begin(); glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_CUBE_MAP, texture); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_NEAREST); for (int face = 0; face < 6; face++) { const unsigned char one[3] = { (unsigned char)(face * 50), (unsigned char)(250 - face * 40), (unsigned char)(face % 2 * 200) }; glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + face, 0, GL_RGB, 1, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, one); }
    glEnable(GL_TEXTURE_CUBE_MAP); for (int axis = 0; axis < 3; axis++) { glTexGeni(GL_S + axis, GL_TEXTURE_GEN_MODE, GL_REFLECTION_MAP); glEnable(GL_TEXTURE_GEN_S + axis); } glEnable(GL_DEPTH_TEST); glMatrixMode(GL_PROJECTION); gluPerspective(60, 1, 0.5, 10); glMatrixMode(GL_MODELVIEW); glTranslatef(0, 0, -2.2f); ball(1, 48); say("reflections"); for (int axis = 0; axis < 3; axis++) glTexGeni(GL_S + axis, GL_TEXTURE_GEN_MODE, GL_NORMAL_MAP); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT); ball(1, 48); say("normals"); glDeleteTextures(1, &texture);

    // Formats, levels, and a texture nobody asked a name for.
    static const unsigned char four[] = { 200, 100, 50, 255, 10, 220, 30, 128, 60, 70, 240, 255, 255, 255, 0, 0 }; static const unsigned int words[] = { 0x80102030, 0xFF405060, 0x00FF00FF, 0xFFFFFF00 }; static const unsigned short twos[] = { 0xFC00, 0x83E0, 0x801F, 0x7FFF }; unsigned char back[16];
    begin(); glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, 4711); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_REPLACE); number("a name of one's own", glIsTexture(4711));
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_BGRA, GL_UNSIGNED_BYTE, four); sheet(); say("blue first"); glReadPixels(3, 3, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, back); number("read blue first", back[0] * 1000 + back[2]); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 2, 1, 0, GL_BGR, GL_UNSIGNED_BYTE, four); sheet(); say("and without alpha"); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_BGRA, GL_UNSIGNED_INT_8_8_8_8_REV, words); sheet(); say("words"); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 2, 2, 0, GL_RGBA, GL_UNSIGNED_INT_8_8_8_8, words); sheet(); say("words the other way"); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 2, 2, 0, GL_BGRA, GL_UNSIGNED_SHORT_1_5_5_5_REV, twos); sheet(); say("short ones");
    glTexSubImage2D(GL_TEXTURE_2D, 0, 1, 0, 1, 1, GL_BGRA, GL_UNSIGNED_BYTE, four); glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, back); number("what is in it", back[4] * 1000000.0 + back[5] * 1000.0 + back[6]); GLint size; glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &size); number("how wide it is", size);
    static unsigned char large[32 * 32 * 3]; for (int index = 0; index < 32 * 32; index++) { large[index * 3] = (unsigned char)(index / 32 * 8); large[index * 3 + 1] = (unsigned char)(index % 32 * 8); large[index * 3 + 2] = 90; } glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_NEAREST);
    number("levels", gluBuild2DMipmaps(GL_TEXTURE_2D, 3, 32, 32, GL_RGB, GL_UNSIGNED_BYTE, large)); glGetTexLevelParameteriv(GL_TEXTURE_2D, 4, GL_TEXTURE_WIDTH, &size); number("a small one", size); begin(); glEnable(GL_TEXTURE_2D); glRectf(-1, -1, 1, 1); glMatrixMode(GL_TEXTURE); glScalef(4, 4, 1); sheet(); say("levels");
    glTexParameteri(GL_TEXTURE_2D, GL_GENERATE_MIPMAP, 1); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB, 32, 32, 0, GL_RGB, GL_UNSIGNED_BYTE, large + 0); glGetTexLevelParameteriv(GL_TEXTURE_2D, 5, GL_TEXTURE_WIDTH, &size); number("made by themselves", size); GLuint own = 4711; glDeleteTextures(1, &own);
    begin(); glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, 0); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST); glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, four); sheet(); say("the one without a name"); failed("textures");
}

static void arrays(void) {
    static const double places[8][3] = { { -1, -1, 0 }, { 0, -1, 0 }, { 0, 1, 0 }, { -1, 1, 0 }, { 0.1, -0.9, 0 }, { 0.9, -0.8, 0 }, { 0.8, 0.9, 0 }, { 0.2, 0.7, 0 } }; static const unsigned char colors[8][4] = { { 255, 0, 0, 255 }, { 0, 255, 0, 255 }, { 0, 0, 255, 255 }, { 255, 255, 0, 255 }, { 0, 255, 255, 255 }, { 255, 0, 255, 255 }, { 255, 255, 255, 255 }, { 0, 0, 0, 255 } };
    begin(); glEnableClientState(GL_VERTEX_ARRAY); glEnableClientState(GL_COLOR_ARRAY); glVertexPointer(3, GL_DOUBLE, 0, places); glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors); glDrawArrays(GL_QUADS, 0, 8); say("arrays"); begin(); glDrawArrays(GL_QUADS, 4, 4); say("a part of them");
    static const unsigned char order[] = { 0, 1, 2, 4, 5, 6 }; static const unsigned int turned[] = { 7, 6, 5, 4 }; begin(); glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_BYTE, order); say("by numbers"); begin(); glDrawElements(GL_POLYGON, 4, GL_UNSIGNED_INT, turned); say("a polygon by numbers"); begin(); glBegin(GL_TRIANGLES); glArrayElement(3); glArrayElement(0); glArrayElement(6); glEnd(); say("one by one");
    static const struct { short x, y; float s, t; signed char normal[3], none; } mixed[4] = { { -1, -1, 0, 0, { 0, 0, 127 }, 0 }, { 1, -1, 1, 0, { 90, 0, 90 }, 0 }, { 1, 1, 1, 1, { 0, 90, 90 }, 0 }, { -1, 1, 0, 1, { -90, 0, 90 }, 0 } }; glDisableClientState(GL_COLOR_ARRAY);
    GLuint texture = picture(GL_RGB, GL_RGB), buffers[2]; begin(); glEnable(GL_TEXTURE_2D); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glEnable(GL_NORMALIZE); glEnableClientState(GL_TEXTURE_COORD_ARRAY); glEnableClientState(GL_NORMAL_ARRAY); glVertexPointer(2, GL_SHORT, sizeof mixed[0], &mixed[0].x); glTexCoordPointer(2, GL_FLOAT, sizeof mixed[0], &mixed[0].s); glNormalPointer(GL_BYTE, sizeof mixed[0], mixed[0].normal); glDrawArrays(GL_QUADS, 0, 4); say("all together");
    glGenBuffers(2, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof mixed, mixed, GL_STATIC_DRAW); glVertexPointer(2, GL_SHORT, sizeof mixed[0], NULL); glTexCoordPointer(2, GL_FLOAT, sizeof mixed[0], (void *)4); glNormalPointer(GL_BYTE, sizeof mixed[0], (void *)12); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); static const unsigned short wide[] = { 9, 9, 0, 1, 2, 3 }; glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof wide, wide, GL_STATIC_DRAW); begin(); glEnable(GL_TEXTURE_2D); glEnable(GL_LIGHTING); glEnable(GL_LIGHT0); glEnable(GL_NORMALIZE); glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, (void *)4); say("from buffers");
    glBindBuffer(GL_ARRAY_BUFFER, 0); glColorPointer(4, GL_UNSIGNED_BYTE, 0, colors); glEnableClientState(GL_COLOR_ARRAY); begin(); glDrawElements(GL_QUADS, 4, GL_UNSIGNED_SHORT, (void *)4); say("some of each"); unsigned char *mapped = glMapBuffer(GL_ELEMENT_ARRAY_BUFFER, GL_READ_WRITE); number("mapped", mapped ? mapped[8] + mapped[9] : -1); glUnmapBuffer(GL_ELEMENT_ARRAY_BUFFER);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, 0); glDeleteBuffers(2, buffers); glDeleteTextures(1, &texture); glDisableClientState(GL_VERTEX_ARRAY); glDisableClientState(GL_COLOR_ARRAY); glDisableClientState(GL_NORMAL_ARRAY); glDisableClientState(GL_TEXTURE_COORD_ARRAY); failed("arrays");
}

static void lists(void) {
    GLuint first = glGenLists(4); number("lists", first > 0 && glIsList(first + 3)); static const float triangle[3][2] = { { 0, 0 }, { 0.8f, 0 }, { 0, 0.8f } };
    glNewList(first, GL_COMPILE); glBegin(GL_TRIANGLES); glVertex2f(0, 0); glVertex2f(0.8f, 0); glColor3f(1, 1, 0); glVertex2f(0, 0.8f); glEnd(); glEndList(); begin(); glColor3f(1, 0, 0); say("nothing is done yet"); glCallList(first); glRotatef(90, 0, 0, 1); glCallList(first); say("a list twice");
    glNewList(first + 1, GL_COMPILE_AND_EXECUTE); glPushMatrix(); glRotatef(180, 0, 0, 1); glColor3ub(0, 200, 255); glCallList(first); glPopMatrix(); glEnable(GL_BLEND); glBlendFunc(GL_ONE, GL_ONE); glEndList(); say("a list in a list"); number("it is set", glIsEnabled(GL_BLEND)); begin(); glCallList(first + 1); say("the same again"); number("set again", glIsEnabled(GL_BLEND));
    glNewList(first + 2, GL_COMPILE); glEnableClientState(GL_VERTEX_ARRAY); glVertexPointer(2, GL_FLOAT, 0, triangle); glDrawArrays(GL_TRIANGLES, 0, 3); glTranslatef(-0.8f, -0.8f, 0); glEndList(); glDisableClientState(GL_VERTEX_ARRAY); glNewList(first + 3, GL_COMPILE); glClearColor(0, 0.3f, 0, 1); glClear(GL_COLOR_BUFFER_BIT); glEndList();
    begin(); static const GLubyte order[] = { 3, 2, 2, 0 }; glListBase(first); glCallLists(4, GL_UNSIGNED_BYTE, order); glListBase(0); say("four lists"); glDeleteLists(first, 4); number("gone", glIsList(first)); glNewList(5, GL_COMPILE); glNewList(6, GL_COMPILE); failed("two at once"); glEndList(); glEndList(); failed("one end too many"); glDeleteLists(5, 1);
    // What is kept for a while.
    begin(); glColor3f(0, 1, 0); glPushAttrib(GL_CURRENT_BIT | GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_VIEWPORT_BIT | GL_LIGHTING_BIT); glColor3f(1, 0, 0); glEnable(GL_LIGHTING); glClearColor(1, 1, 1, 1); glViewport(0, 0, 10, 10); glShadeModel(GL_FLAT); glLineWidth(3); glPopAttrib(); glRectf(-0.5f, -0.5f, 0.5f, 0.5f); say("as it was before"); float width; glGetFloatv(GL_LINE_WIDTH, &width); number("but not this", (double)width); glLineWidth(1); GLint model; glGetIntegerv(GL_SHADE_MODEL, &model); number("the model", model); glPopAttrib(); failed("nothing is kept"); failed("lists");
}

static void others(void) {
    static const double plane[4] = { 1, 0.5, 0, 0.2 }, over[4] = { 0, -1, 0, 0.4 }; begin(); glRotatef(20, 0, 0, 1); glClipPlane(GL_CLIP_PLANE0, plane); glLoadIdentity(); glClipPlane(GL_CLIP_PLANE4, over); glEnable(GL_CLIP_PLANE0); glEnable(GL_CLIP_PLANE4); glRectf(-0.9f, -0.9f, 0.9f, 0.9f); say("cut off");
    begin(); glEnable(GL_STENCIL_TEST); glStencilFunc(GL_ALWAYS, 1, 1); glStencilOp(GL_KEEP, GL_KEEP, GL_REPLACE); glColorMask(0, 0, 0, 0); glRectf(-0.5f, -1, 0.5f, 1); glColorMask(1, 1, 1, 1); glStencilFunc(GL_EQUAL, 1, 1); glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP); glColor3f(1, 0.5f, 0); glRectf(-1, -0.5f, 1, 0.5f); glDisable(GL_STENCIL_TEST); say("through a stencil");
    begin(); glEnable(GL_DEPTH_TEST); glClearDepth(0.5); glClear(GL_DEPTH_BUFFER_BIT); glClearDepth(1); glBegin(GL_QUADS); glVertex3f(-1, -1, -1); glVertex3f(1, -1, 1); glVertex3f(1, 1, 1); glVertex3f(-1, 1, -1); glEnd(); glDepthRange(0, 0.4); glColor3f(1, 0, 0); glRectf(0.2f, 0.2f, 0.8f, 0.8f); glDepthRange(0, 1); say("depths");
    static const GLenum asked[] = { GL_LIGHTING, GL_CULL_FACE, GL_NORMALIZE, GL_POLYGON_MODE, GL_SHADE_MODEL, GL_FOG_MODE, GL_ALPHA_TEST_FUNC, GL_COLOR_MATERIAL_FACE, GL_MAX_LIGHTS, GL_LIST_INDEX, GL_RGBA_MODE, GL_DEPTH_BITS }; glFogi(GL_FOG_MODE, GL_EXP); glAlphaFunc(GL_LESS, 0.25f); for (size_t index = 0; index < sizeof asked / sizeof asked[0]; index++) { GLint values[4] = { -1, -1, -1, -1 }; glGetIntegerv(asked[index], values); number("asked", values[0]); }
    glColor4f(0.25f, 0.5f, 0.75f, 1); glNormal3b(127, 0, -128); float four[4]; glGetFloatv(GL_CURRENT_COLOR, four); number("a color", (double)four[1]); glGetFloatv(GL_CURRENT_NORMAL, four); number("a normal", (double)four[2]); glColor3i(2147483647, 0, -2147483647 - 1); glGetFloatv(GL_CURRENT_COLOR, four); number("of whole numbers", (double)(four[0] * 100 + four[1] * 10 + four[2])); printf("%s\n", (const char *)gluErrorString(GL_INVALID_VALUE)); glBegin(99); failed("no such shape"); glEnd(); failed("an end alone"); failed("others");
}

static GLuint programOf(const char *start, const char *corners, const char *pixels) {
    GLuint program = glCreateProgram();
    for (int side = 0; side < 2; side++) {
        GLuint shader = glCreateShader(side ? GL_FRAGMENT_SHADER : GL_VERTEX_SHADER); const char *text[2] = { start, side ? pixels : corners }; GLint isRight = 0; char problem[500];
        glShaderSource(shader, 2, text, NULL); glCompileShader(shader); glGetShaderiv(shader, GL_COMPILE_STATUS, &isRight); if (!isRight) { glGetShaderInfoLog(shader, sizeof problem, NULL, problem); printf("PROBLEM %s\n", problem); }
        glAttachShader(program, shader); glDeleteShader(shader);
    }
    glLinkProgram(program); GLint isRight = 0; glGetProgramiv(program, GL_LINK_STATUS, &isRight); if (!isRight) { char problem[500]; glGetProgramInfoLog(program, sizeof problem, NULL, problem); printf("PROBLEM %s\n", problem); }
    glUseProgram(program); return program;
}

static void programs(void) { // in the language of old
    static const float red[4] = { 1, 0.3f, 0.2f, 1 }, white[4] = { 1, 1, 1, 1 }, side[4] = { 1, 1, 1, 0 }; GLuint texture = picture(GL_RGB, GL_RGB);
    begin(); glMatrixMode(GL_PROJECTION); gluPerspective(60, 1, 0.5, 10); glMatrixMode(GL_MODELVIEW); glTranslatef(0, 0, -2); glLightfv(GL_LIGHT0, GL_POSITION, side); glMaterialfv(GL_FRONT, GL_DIFFUSE, red); glMaterialfv(GL_FRONT, GL_SPECULAR, white); glMaterialf(GL_FRONT, GL_SHININESS, 20); glEnable(GL_DEPTH_TEST); glRotatef(20, 1, 1, 0);
    GLuint program = programOf("", "varying vec3 normal, eye;\nvoid main() { normal = gl_NormalMatrix * gl_Normal; eye = vec3(gl_ModelViewMatrix * gl_Vertex); gl_TexCoord[0] = gl_TextureMatrix[0] * gl_MultiTexCoord0; gl_FrontColor = gl_Color; gl_Position = ftransform(); }",
        "varying vec3 normal, eye; uniform sampler2D picture;\nvoid main() { vec3 n = normalize(normal), way = normalize(gl_LightSource[0].position.xyz); float facing = max(dot(n, way), 0.0), shine = pow(max(dot(n, gl_LightSource[0].halfVector.xyz), 0.0), gl_FrontMaterial.shininess);\n vec4 color = gl_FrontLightModelProduct.sceneColor + gl_FrontLightProduct[0].ambient + gl_FrontLightProduct[0].diffuse * facing; gl_FragColor = color * texture2D(picture, gl_TexCoord[0].st) * gl_Color + gl_FrontLightProduct[0].specular * shine; }");
    glColor3f(0.9f, 1, 0.8f); ball(0.9, 40); say("light by a program"); glDeleteProgram(program);
    begin(); program = programOf("#version 120\n", "attribute float extra; uniform vec2 moved = vec2(0.25, -0.25); const float list[3] = float[3](0.2, 0.5, 1); varying vec4 color; float twice(float x) { return x * 2; } void main() { color = gl_Color * list[1] + vec4(extra, 0, max(gl_Vertex.x, 0), 1); gl_Position = gl_ModelViewProjectionMatrix * gl_Vertex + vec4(moved * twice(1), 0, 0); }",
        "varying vec4 color; uniform float least[2]; uniform int count = 3; void main() { float sum = 0; for (int i = 0; i < count; i++) sum += i; vec4 o = clamp(color, 0, 1); o.g = mix(o.g, sum / 6, .5); if (gl_FragCoord.x < least[1]) discard; gl_FragData[0] = o; }");
    glUniform1fv(glGetUniformLocation(program, "least"), 2, (const float[]){ 0, 20 }); GLint extra = glGetAttribLocation(program, "extra"); number("an attribute", extra > 0); glVertexAttrib1f((GLuint)extra, 0.3f); glColor3f(0.4f, 0.8f, 1); glRectf(-0.9f, -0.9f, 0.9f, 0.9f); say("numbers that become others"); GLfloat start[2]; glGetUniformfv(program, glGetUniformLocation(program, "moved"), start); number("a uniform's start", (double)start[1]);
    GLuint list = glGenLists(1); glNewList(list, GL_COMPILE); glUseProgram(program); glUniform1i(glGetUniformLocation(program, "count"), 1); glRectf(-0.5f, -0.5f, 0.5f, 0.5f); glUseProgram(0); glColor3f(1, 1, 1); glRectf(-1, -1, -0.7f, 1); glEndList(); begin(); glCallList(list); say("a program in a list"); glDeleteLists(list, 1); glDeleteProgram(program);
    begin(); static const float color[4] = { 0.2f, 0.9f, 0.4f, 1 }; glFogfv(GL_FOG_COLOR, color); glFogf(GL_FOG_START, 0); glFogf(GL_FOG_END, 2); glEnable(GL_POINT_SMOOTH); glDisable(GL_POINT_SMOOTH); glPointSize(40); glDepthRange(0.25, 0.75); program = programOf("#version 120\n", "void main() { gl_Position = gl_Vertex; gl_FogFragCoord = 0.5; }", "void main() { gl_FragColor = vec4(gl_Fog.color.rgb * (gl_Fog.end - gl_FogFragCoord) * gl_Fog.scale, 1.0) + vec4(gl_DepthRange.near, 0.0, gl_DepthRange.diff, 0.0); }"); glBegin(GL_POINTS); glVertex2f(0, 0); glEnd(); glDepthRange(0, 1); say("fog by a program"); glDeleteProgram(program); glDeleteTextures(1, &texture); failed("programs");
}

static void core(void) { // the language of OpenGL 3.3
    static const float places[] = { -1, -1, 1, 0, 0, 1, -1, 0, 1, 0, 1, 1, 0, 0, 1, -1, 1, 1, 1, 1 }; static const unsigned short order[] = { 0, 1, 2, 2, 1, 3, 999, 0, 1, 2 }; GLuint array, buffers[2];
    glGenVertexArrays(1, &array); glBindVertexArray(array); glGenBuffers(2, buffers); glBindBuffer(GL_ARRAY_BUFFER, buffers[0]); glBufferData(GL_ARRAY_BUFFER, sizeof places, places, GL_STATIC_DRAW); glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, buffers[1]); glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof order, order, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 20, NULL); glEnableVertexAttribArray(0); glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 20, (void *)8); glEnableVertexAttribArray(1); glViewport(0, 0, SIDE, SIDE); glClearColor(0.1f, 0.2f, 0.3f, 1); glClear(GL_COLOR_BUFFER_BIT); static const unsigned char four[] = { 255, 90, 120, 200 }; GLuint texture; glPixelStorei(GL_UNPACK_ALIGNMENT, 1); glGenTextures(1, &texture); glBindTexture(GL_TEXTURE_2D, texture); glTexImage2D(GL_TEXTURE_2D, 0, GL_RED, 2, 2, 0, GL_RED, GL_UNSIGNED_BYTE, four); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    GLuint program = programOf("#version 330 core\n", "layout (location = 0) in vec2 place; layout (location = 1) in vec3 color; out Passed { vec3 color; vec2 way; flat int copy; } to; uniform mat4 turned = mat4(1); void main() { to.color = color; to.way = place * .5 + .5; to.copy = gl_InstanceID; gl_Position = turned * vec4(place * (gl_InstanceID == 0 ? 1 : 0.5), 0, 1); }",
        "in Passed { vec3 color; vec2 way; flat int copy; } from; out vec4 result; uniform sampler2D picture; void main() { float red = texture(picture, from.way).r; result = vec4(from.copy == 1 ? from.color.bgr : from.color, 1.0) * (0.5 + red / 2); uint bits = uint(from.way.x * 8) & 1u; if (bits != 0u) result.b += .25; }"); (void)program;
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, NULL); say("three point three"); glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, 2); say("two copies"); glClear(GL_COLOR_BUFFER_BIT); glEnable(GL_PRIMITIVE_RESTART); glPrimitiveRestartIndex(999); glDrawElements(GL_TRIANGLE_STRIP, 10, GL_UNSIGNED_SHORT, NULL); glDisable(GL_PRIMITIVE_RESTART); say("a break"); glClear(GL_COLOR_BUFFER_BIT); glDrawElementsBaseVertex(GL_TRIANGLES, 3, GL_UNSIGNED_SHORT, NULL, 1); say("further on"); failed("core");
}

#ifdef USES_APPLE
static void open(int isCore) {
    CGLPixelFormatAttribute wanted[] = { kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)(isCore ? kCGLOGLPVersion_3_2_Core : kCGLOGLPVersion_Legacy), kCGLPFAColorSize, 24, kCGLPFAAlphaSize, 8, kCGLPFAAccelerated, 0 }; CGLPixelFormatObj format; CGLContextObj context; GLint count; GLuint frame, color, depth;
    CGLChoosePixelFormat(wanted, &format, &count); CGLCreateContext(format, NULL, &context); CGLSetCurrentContext(context);
    glGenFramebuffersEXT(1, &frame); glBindFramebufferEXT(0x8D40, frame); glGenRenderbuffersEXT(1, &color); glBindRenderbufferEXT(0x8D41, color); glRenderbufferStorageEXT(0x8D41, GL_RGBA8, SIDE, SIDE); glFramebufferRenderbufferEXT(0x8D40, 0x8CE0, 0x8D41, color); glGenRenderbuffersEXT(1, &depth); glBindRenderbufferEXT(0x8D41, depth); glRenderbufferStorageEXT(0x8D41, 0x88F0, SIDE, SIDE); glFramebufferRenderbufferEXT(0x8D40, 0x8D00, 0x8D41, depth); glFramebufferRenderbufferEXT(0x8D40, 0x8D20, 0x8D41, depth);
}
#endif

int main(void) {
#ifdef USES_APPLE
    open(0);
#else
    Space *space = createSpace(SIDE, SIDE, 1, SpaceDepth | SpaceStencil | SpaceDesktop);
    if (!space) { printf("PROBLEM there is no space\n"); return 1; }
    fprintf(stderr, "%s, %s\n", (const char *)glGetString(GL_RENDERER), (const char *)glGetString(GL_VERSION));
#endif
    shapes(); matrices(); lights(); fogs(); textures(); arrays(); lists(); others(); programs();
#ifdef USES_APPLE
    open(1);
#endif
    core();
#ifndef USES_APPLE
    releaseSpace(space);
#endif
    printf("desktop done\n");
    return 0;
}
