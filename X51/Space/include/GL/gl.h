// Desktop OpenGL as X51 has it, for a space made with SpaceDesktop (Space.h): what version 2.1 has, as far as programs use it
// much, and all of OpenGL ES 3.0 besides, whose functions are the same. Shaders may be GLSL 1.10 to 3.30.
//
// What is not here: textures of one dimension, glTexEnv with GL_COMBINE, glDrawPixels, glBitmap and glRasterPos,
// selection, evaluators, the accumulation buffer, separate specular color, geometry shaders. Without effect: lines and
// polygons with patterns, logical operations, GL_POINT_SMOOTH and its like, borders of textures. glTexImage in a list is
// done at once. The alpha test and glClipPlane are only for drawing without shaders of one's own.
#ifndef GL_GL_H
#define GL_GL_H

#include <GLES3/gl3.h>

typedef double GLdouble, GLclampd;
typedef void GLvoid;

#define GL_VERSION_1_1 1
#define GL_VERSION_1_2 1
#define GL_VERSION_1_3 1
#define GL_VERSION_1_4 1
#define GL_VERSION_1_5 1
#define GL_VERSION_2_0 1
#define GL_VERSION_2_1 1
#define GL_QUADS 7
#define GL_QUAD_STRIP 8
#define GL_POLYGON 9
#define GL_DOUBLE 0x140A
#define GL_BGR 0x80E0
#define GL_BGRA 0x80E1
#define GL_UNSIGNED_INT_8_8_8_8 0x8035
#define GL_UNSIGNED_INT_8_8_8_8_REV 0x8367
#define GL_UNSIGNED_SHORT_1_5_5_5_REV 0x8366
#define GL_ALPHA4 0x803B
#define GL_ALPHA8 0x803C
#define GL_LUMINANCE4 0x803F
#define GL_LUMINANCE8 0x8040
#define GL_LUMINANCE16 0x8042
#define GL_LUMINANCE4_ALPHA4 0x8043
#define GL_LUMINANCE8_ALPHA8 0x8045
#define GL_R3_G3_B2 0x2A10
#define GL_RGB4 0x804F
#define GL_RGB5 0x8050
#define GL_RGB10 0x8052
#define GL_RGB12 0x8053
#define GL_RGB16 0x8054
#define GL_RGBA2 0x8055
#define GL_RGBA12 0x805A
#define GL_RGBA16 0x805B
#define GL_COMPRESSED_RGB 0x84ED
#define GL_COMPRESSED_RGBA 0x84EE
#define GL_SRGB_ALPHA 0x8C42
#define GL_DEPTH_COMPONENT32 0x81A7
#define GL_MODELVIEW 0x1700
#define GL_PROJECTION 0x1701
#define GL_MATRIX_MODE 0xBA0
#define GL_MODELVIEW_MATRIX 0xBA6
#define GL_PROJECTION_MATRIX 0xBA7
#define GL_TEXTURE_MATRIX 0xBA8
#define GL_MODELVIEW_STACK_DEPTH 0xBA3
#define GL_PROJECTION_STACK_DEPTH 0xBA4
#define GL_TEXTURE_STACK_DEPTH 0xBA5
#define GL_MAX_MODELVIEW_STACK_DEPTH 0xD36
#define GL_MAX_PROJECTION_STACK_DEPTH 0xD38
#define GL_MAX_TEXTURE_STACK_DEPTH 0xD39
#define GL_TRANSPOSE_MODELVIEW_MATRIX 0x84E3
#define GL_TRANSPOSE_PROJECTION_MATRIX 0x84E4
#define GL_LIGHTING 0xB50
#define GL_LIGHT0 0x4000
#define GL_LIGHT1 0x4001
#define GL_LIGHT2 0x4002
#define GL_LIGHT3 0x4003
#define GL_LIGHT4 0x4004
#define GL_LIGHT5 0x4005
#define GL_LIGHT6 0x4006
#define GL_LIGHT7 0x4007
#define GL_MAX_LIGHTS 0xD31
#define GL_AMBIENT 0x1200
#define GL_DIFFUSE 0x1201
#define GL_SPECULAR 0x1202
#define GL_POSITION 0x1203
#define GL_SPOT_DIRECTION 0x1204
#define GL_SPOT_EXPONENT 0x1205
#define GL_SPOT_CUTOFF 0x1206
#define GL_CONSTANT_ATTENUATION 0x1207
#define GL_LINEAR_ATTENUATION 0x1208
#define GL_QUADRATIC_ATTENUATION 0x1209
#define GL_EMISSION 0x1600
#define GL_SHININESS 0x1601
#define GL_AMBIENT_AND_DIFFUSE 0x1602
#define GL_LIGHT_MODEL_AMBIENT 0xB53
#define GL_LIGHT_MODEL_LOCAL_VIEWER 0xB51
#define GL_LIGHT_MODEL_TWO_SIDE 0xB52
#define GL_COLOR_MATERIAL 0xB57
#define GL_COLOR_MATERIAL_FACE 0xB55
#define GL_COLOR_MATERIAL_PARAMETER 0xB56
#define GL_NORMALIZE 0xBA1
#define GL_RESCALE_NORMAL 0x803A
#define GL_SHADE_MODEL 0xB54
#define GL_FLAT 0x1D00
#define GL_SMOOTH 0x1D01
#define GL_FOG 0xB60
#define GL_FOG_MODE 0xB65
#define GL_FOG_DENSITY 0xB62
#define GL_FOG_START 0xB63
#define GL_FOG_END 0xB64
#define GL_FOG_COLOR 0xB66
#define GL_FOG_INDEX 0xB61
#define GL_EXP 0x800
#define GL_EXP2 0x801
#define GL_ALPHA_TEST 0xBC0
#define GL_ALPHA_TEST_FUNC 0xBC1
#define GL_ALPHA_TEST_REF 0xBC2
#define GL_CLIP_PLANE0 0x3000
#define GL_CLIP_PLANE1 0x3001
#define GL_CLIP_PLANE2 0x3002
#define GL_CLIP_PLANE3 0x3003
#define GL_CLIP_PLANE4 0x3004
#define GL_CLIP_PLANE5 0x3005
#define GL_MAX_CLIP_PLANES 0xD32
#define GL_TEXTURE_ENV 0x2300
#define GL_TEXTURE_ENV_MODE 0x2200
#define GL_TEXTURE_ENV_COLOR 0x2201
#define GL_MODULATE 0x2100
#define GL_DECAL 0x2101
#define GL_ADD 0x104
#define GL_TEXTURE_GEN_S 0xC60
#define GL_TEXTURE_GEN_T 0xC61
#define GL_TEXTURE_GEN_R 0xC62
#define GL_TEXTURE_GEN_Q 0xC63
#define GL_TEXTURE_GEN_MODE 0x2500
#define GL_OBJECT_LINEAR 0x2401
#define GL_EYE_LINEAR 0x2400
#define GL_SPHERE_MAP 0x2402
#define GL_REFLECTION_MAP 0x8512
#define GL_NORMAL_MAP 0x8511
#define GL_OBJECT_PLANE 0x2501
#define GL_EYE_PLANE 0x2502
#define GL_S 0x2000
#define GL_T 0x2001
#define GL_R 0x2002
#define GL_Q 0x2003
#define GL_MAX_TEXTURE_UNITS 0x84E2
#define GL_MAX_TEXTURE_COORDS 0x8871
#define GL_CLIENT_ACTIVE_TEXTURE 0x84E1
#define GL_CLAMP 0x2900
#define GL_CLAMP_TO_BORDER 0x812D
#define GL_GENERATE_MIPMAP 0x8191
#define GL_TEXTURE_BORDER_COLOR 0x1004
#define GL_TEXTURE_PRIORITY 0x8066
#define GL_TEXTURE_LOD_BIAS 0x8501
#define GL_DEPTH_TEXTURE_MODE 0x884B
#define GL_TEXTURE_WIDTH 0x1000
#define GL_TEXTURE_HEIGHT 0x1001
#define GL_TEXTURE_DEPTH 0x8071
#define GL_TEXTURE_INTERNAL_FORMAT 0x1003
#define GL_VERTEX_ARRAY 0x8074
#define GL_NORMAL_ARRAY 0x8075
#define GL_COLOR_ARRAY 0x8076
#define GL_TEXTURE_COORD_ARRAY 0x8078
#define GL_SECONDARY_COLOR_ARRAY 0x845E
#define GL_FOG_COORD_ARRAY 0x8457
#define GL_CURRENT_COLOR 0xB00
#define GL_CURRENT_NORMAL 0xB02
#define GL_CURRENT_TEXTURE_COORDS 0xB03
#define GL_CURRENT_SECONDARY_COLOR 0x8459
#define GL_COMPILE 0x1300
#define GL_COMPILE_AND_EXECUTE 0x1301
#define GL_LIST_BASE 0xB32
#define GL_LIST_INDEX 0xB33
#define GL_LIST_MODE 0xB30
#define GL_MAX_LIST_NESTING 0xB31
#define GL_2_BYTES 0x1407
#define GL_3_BYTES 0x1408
#define GL_4_BYTES 0x1409
#define GL_POLYGON_MODE 0xB40
#define GL_POINT 0x1B00
#define GL_LINE 0x1B01
#define GL_FILL 0x1B02
#define GL_POINT_SIZE 0xB11
#define GL_POINT_SIZE_RANGE 0xB12
#define GL_POINT_SMOOTH 0xB10
#define GL_LINE_SMOOTH 0xB20
#define GL_POLYGON_SMOOTH 0xB41
#define GL_LINE_WIDTH_RANGE 0xB22
#define GL_LINE_STIPPLE 0xB24
#define GL_POLYGON_STIPPLE 0xB42
#define GL_MULTISAMPLE 0x809D
#define GL_POINT_SPRITE 0x8861
#define GL_PROGRAM_POINT_SIZE 0x8642
#define GL_VERTEX_PROGRAM_POINT_SIZE 0x8642
#define GL_FRAMEBUFFER_SRGB 0x8DB9
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F
#define GL_COLOR_LOGIC_OP 0xBF2
#define GL_PERSPECTIVE_CORRECTION_HINT 0xC50
#define GL_POINT_SMOOTH_HINT 0xC51
#define GL_LINE_SMOOTH_HINT 0xC52
#define GL_POLYGON_SMOOTH_HINT 0xC53
#define GL_FOG_HINT 0xC54
#define GL_TEXTURE_COMPRESSION_HINT 0x84EF
#define GL_CURRENT_BIT 1
#define GL_POINT_BIT 2
#define GL_LINE_BIT 4
#define GL_POLYGON_BIT 8
#define GL_POLYGON_STIPPLE_BIT 0x10
#define GL_PIXEL_MODE_BIT 0x20
#define GL_LIGHTING_BIT 0x40
#define GL_FOG_BIT 0x80
#define GL_ACCUM_BUFFER_BIT 0x200
#define GL_VIEWPORT_BIT 0x800
#define GL_TRANSFORM_BIT 0x1000
#define GL_ENABLE_BIT 0x2000
#define GL_HINT_BIT 0x8000
#define GL_EVAL_BIT 0x10000
#define GL_LIST_BIT 0x20000
#define GL_TEXTURE_BIT 0x40000
#define GL_SCISSOR_BIT 0x80000
#define GL_ALL_ATTRIB_BITS 0xFFFFF
#define GL_ATTRIB_STACK_DEPTH 0xBB0
#define GL_MAX_ATTRIB_STACK_DEPTH 0xD35
#define GL_DOUBLEBUFFER 0xC32
#define GL_RGBA_MODE 0xC31
#define GL_DRAW_BUFFER 0xC01
#define GL_FRONT_LEFT 0x400
#define GL_FRONT_RIGHT 0x401
#define GL_BACK_LEFT 0x402
#define GL_BACK_RIGHT 0x403
#define GL_LEFT 0x406
#define GL_RIGHT 0x407
#define GL_STACK_OVERFLOW 0x503
#define GL_STACK_UNDERFLOW 0x504
#define GL_PRIMITIVE_RESTART 0x8F9D
#define GL_PRIMITIVE_RESTART_INDEX 0x8F9E
#define GL_READ_ONLY 0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_CONTEXT_CORE_PROFILE_BIT 1
#define GL_CONTEXT_COMPATIBILITY_PROFILE_BIT 2

// MARK: Corners between glBegin and glEnd, and what they get
void glBegin(GLenum mode);
void glEnd(void);
void glVertex2d(GLdouble x, GLdouble y);
void glVertex2dv(const GLdouble *values);
void glVertex2f(GLfloat x, GLfloat y);
void glVertex2fv(const GLfloat *values);
void glVertex2i(GLint x, GLint y);
void glVertex2iv(const GLint *values);
void glVertex2s(GLshort x, GLshort y);
void glVertex2sv(const GLshort *values);
void glVertex3d(GLdouble x, GLdouble y, GLdouble z);
void glVertex3dv(const GLdouble *values);
void glVertex3f(GLfloat x, GLfloat y, GLfloat z);
void glVertex3fv(const GLfloat *values);
void glVertex3i(GLint x, GLint y, GLint z);
void glVertex3iv(const GLint *values);
void glVertex3s(GLshort x, GLshort y, GLshort z);
void glVertex3sv(const GLshort *values);
void glVertex4d(GLdouble x, GLdouble y, GLdouble z, GLdouble w);
void glVertex4dv(const GLdouble *values);
void glVertex4f(GLfloat x, GLfloat y, GLfloat z, GLfloat w);
void glVertex4fv(const GLfloat *values);
void glVertex4i(GLint x, GLint y, GLint z, GLint w);
void glVertex4iv(const GLint *values);
void glVertex4s(GLshort x, GLshort y, GLshort z, GLshort w);
void glVertex4sv(const GLshort *values);
void glColor3b(GLbyte red, GLbyte green, GLbyte blue);
void glColor3bv(const GLbyte *values);
void glColor3d(GLdouble red, GLdouble green, GLdouble blue);
void glColor3dv(const GLdouble *values);
void glColor3f(GLfloat red, GLfloat green, GLfloat blue);
void glColor3fv(const GLfloat *values);
void glColor3i(GLint red, GLint green, GLint blue);
void glColor3iv(const GLint *values);
void glColor3s(GLshort red, GLshort green, GLshort blue);
void glColor3sv(const GLshort *values);
void glColor3ub(GLubyte red, GLubyte green, GLubyte blue);
void glColor3ubv(const GLubyte *values);
void glColor3ui(GLuint red, GLuint green, GLuint blue);
void glColor3uiv(const GLuint *values);
void glColor3us(GLushort red, GLushort green, GLushort blue);
void glColor3usv(const GLushort *values);
void glColor4b(GLbyte red, GLbyte green, GLbyte blue, GLbyte alpha);
void glColor4bv(const GLbyte *values);
void glColor4d(GLdouble red, GLdouble green, GLdouble blue, GLdouble alpha);
void glColor4dv(const GLdouble *values);
void glColor4f(GLfloat red, GLfloat green, GLfloat blue, GLfloat alpha);
void glColor4fv(const GLfloat *values);
void glColor4i(GLint red, GLint green, GLint blue, GLint alpha);
void glColor4iv(const GLint *values);
void glColor4s(GLshort red, GLshort green, GLshort blue, GLshort alpha);
void glColor4sv(const GLshort *values);
void glColor4ub(GLubyte red, GLubyte green, GLubyte blue, GLubyte alpha);
void glColor4ubv(const GLubyte *values);
void glColor4ui(GLuint red, GLuint green, GLuint blue, GLuint alpha);
void glColor4uiv(const GLuint *values);
void glColor4us(GLushort red, GLushort green, GLushort blue, GLushort alpha);
void glColor4usv(const GLushort *values);
void glNormal3b(GLbyte x, GLbyte y, GLbyte z);
void glNormal3bv(const GLbyte *values);
void glNormal3d(GLdouble x, GLdouble y, GLdouble z);
void glNormal3dv(const GLdouble *values);
void glNormal3f(GLfloat x, GLfloat y, GLfloat z);
void glNormal3fv(const GLfloat *values);
void glNormal3i(GLint x, GLint y, GLint z);
void glNormal3iv(const GLint *values);
void glNormal3s(GLshort x, GLshort y, GLshort z);
void glNormal3sv(const GLshort *values);
void glTexCoord1d(GLdouble s);
void glTexCoord1dv(const GLdouble *values);
void glTexCoord1f(GLfloat s);
void glTexCoord1fv(const GLfloat *values);
void glTexCoord1i(GLint s);
void glTexCoord1iv(const GLint *values);
void glTexCoord1s(GLshort s);
void glTexCoord1sv(const GLshort *values);
void glTexCoord2d(GLdouble s, GLdouble t);
void glTexCoord2dv(const GLdouble *values);
void glTexCoord2f(GLfloat s, GLfloat t);
void glTexCoord2fv(const GLfloat *values);
void glTexCoord2i(GLint s, GLint t);
void glTexCoord2iv(const GLint *values);
void glTexCoord2s(GLshort s, GLshort t);
void glTexCoord2sv(const GLshort *values);
void glTexCoord3d(GLdouble s, GLdouble t, GLdouble r);
void glTexCoord3dv(const GLdouble *values);
void glTexCoord3f(GLfloat s, GLfloat t, GLfloat r);
void glTexCoord3fv(const GLfloat *values);
void glTexCoord3i(GLint s, GLint t, GLint r);
void glTexCoord3iv(const GLint *values);
void glTexCoord3s(GLshort s, GLshort t, GLshort r);
void glTexCoord3sv(const GLshort *values);
void glTexCoord4d(GLdouble s, GLdouble t, GLdouble r, GLdouble q);
void glTexCoord4dv(const GLdouble *values);
void glTexCoord4f(GLfloat s, GLfloat t, GLfloat r, GLfloat q);
void glTexCoord4fv(const GLfloat *values);
void glTexCoord4i(GLint s, GLint t, GLint r, GLint q);
void glTexCoord4iv(const GLint *values);
void glTexCoord4s(GLshort s, GLshort t, GLshort r, GLshort q);
void glTexCoord4sv(const GLshort *values);
void glMultiTexCoord1d(GLenum unit, GLdouble s);
void glMultiTexCoord1dv(GLenum unit, const GLdouble *values);
void glMultiTexCoord1f(GLenum unit, GLfloat s);
void glMultiTexCoord1fv(GLenum unit, const GLfloat *values);
void glMultiTexCoord1i(GLenum unit, GLint s);
void glMultiTexCoord1iv(GLenum unit, const GLint *values);
void glMultiTexCoord1s(GLenum unit, GLshort s);
void glMultiTexCoord1sv(GLenum unit, const GLshort *values);
void glMultiTexCoord2d(GLenum unit, GLdouble s, GLdouble t);
void glMultiTexCoord2dv(GLenum unit, const GLdouble *values);
void glMultiTexCoord2f(GLenum unit, GLfloat s, GLfloat t);
void glMultiTexCoord2fv(GLenum unit, const GLfloat *values);
void glMultiTexCoord2i(GLenum unit, GLint s, GLint t);
void glMultiTexCoord2iv(GLenum unit, const GLint *values);
void glMultiTexCoord2s(GLenum unit, GLshort s, GLshort t);
void glMultiTexCoord2sv(GLenum unit, const GLshort *values);
void glMultiTexCoord3d(GLenum unit, GLdouble s, GLdouble t, GLdouble r);
void glMultiTexCoord3dv(GLenum unit, const GLdouble *values);
void glMultiTexCoord3f(GLenum unit, GLfloat s, GLfloat t, GLfloat r);
void glMultiTexCoord3fv(GLenum unit, const GLfloat *values);
void glMultiTexCoord3i(GLenum unit, GLint s, GLint t, GLint r);
void glMultiTexCoord3iv(GLenum unit, const GLint *values);
void glMultiTexCoord3s(GLenum unit, GLshort s, GLshort t, GLshort r);
void glMultiTexCoord3sv(GLenum unit, const GLshort *values);
void glMultiTexCoord4d(GLenum unit, GLdouble s, GLdouble t, GLdouble r, GLdouble q);
void glMultiTexCoord4dv(GLenum unit, const GLdouble *values);
void glMultiTexCoord4f(GLenum unit, GLfloat s, GLfloat t, GLfloat r, GLfloat q);
void glMultiTexCoord4fv(GLenum unit, const GLfloat *values);
void glMultiTexCoord4i(GLenum unit, GLint s, GLint t, GLint r, GLint q);
void glMultiTexCoord4iv(GLenum unit, const GLint *values);
void glMultiTexCoord4s(GLenum unit, GLshort s, GLshort t, GLshort r, GLshort q);
void glMultiTexCoord4sv(GLenum unit, const GLshort *values);
void glSecondaryColor3d(GLdouble red, GLdouble green, GLdouble blue);
void glSecondaryColor3dv(const GLdouble *values);
void glSecondaryColor3f(GLfloat red, GLfloat green, GLfloat blue);
void glSecondaryColor3fv(const GLfloat *values);
void glSecondaryColor3ub(GLubyte red, GLubyte green, GLubyte blue);
void glSecondaryColor3ubv(const GLubyte *values);
void glFogCoordf(GLfloat coordinate);
void glFogCoordd(GLdouble coordinate);
void glRectd(GLdouble x1, GLdouble y1, GLdouble x2, GLdouble y2);
void glRectf(GLfloat x1, GLfloat y1, GLfloat x2, GLfloat y2);
void glRecti(GLint x1, GLint y1, GLint x2, GLint y2);
void glRects(GLshort x1, GLshort y1, GLshort x2, GLshort y2);

// MARK: The same from arrays, in memory or in a buffer
void glEnableClientState(GLenum array);
void glDisableClientState(GLenum array);
void glClientActiveTexture(GLenum unit);
void glVertexPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void glNormalPointer(GLenum type, GLsizei stride, const void *pointer);
void glColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void glTexCoordPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void glSecondaryColorPointer(GLint size, GLenum type, GLsizei stride, const void *pointer);
void glFogCoordPointer(GLenum type, GLsizei stride, const void *pointer);
void glArrayElement(GLint index);
void glMultiDrawArrays(GLenum mode, const GLint *firsts, const GLsizei *counts, GLsizei count);
void glMultiDrawElements(GLenum mode, const GLsizei *counts, GLenum type, const void *const *indices, GLsizei count);
void glDrawElementsBaseVertex(GLenum mode, GLsizei count, GLenum type, const void *indices, GLint base);
void glPrimitiveRestartIndex(GLuint index);

// MARK: Matrices
void glMatrixMode(GLenum mode);
void glLoadIdentity(void);
void glLoadMatrixf(const GLfloat *matrix);
void glLoadMatrixd(const GLdouble *matrix);
void glMultMatrixf(const GLfloat *matrix);
void glMultMatrixd(const GLdouble *matrix);
void glLoadTransposeMatrixf(const GLfloat *matrix);
void glMultTransposeMatrixf(const GLfloat *matrix);
void glPushMatrix(void);
void glPopMatrix(void);
void glRotatef(GLfloat angle, GLfloat x, GLfloat y, GLfloat z);
void glRotated(GLdouble angle, GLdouble x, GLdouble y, GLdouble z);
void glScalef(GLfloat x, GLfloat y, GLfloat z);
void glScaled(GLdouble x, GLdouble y, GLdouble z);
void glTranslatef(GLfloat x, GLfloat y, GLfloat z);
void glTranslated(GLdouble x, GLdouble y, GLdouble z);
void glOrtho(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far);
void glFrustum(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top, GLdouble near, GLdouble far);

// MARK: Light, material, fog and textures without shaders
void glLightf(GLenum light, GLenum name, GLfloat value);
void glLighti(GLenum light, GLenum name, GLint value);
void glLightfv(GLenum light, GLenum name, const GLfloat *values);
void glLightiv(GLenum light, GLenum name, const GLint *values);
void glGetLightfv(GLenum light, GLenum name, GLfloat *values);
void glLightModelf(GLenum name, GLfloat value);
void glLightModeli(GLenum name, GLint value);
void glLightModelfv(GLenum name, const GLfloat *values);
void glMaterialf(GLenum face, GLenum name, GLfloat value);
void glMateriali(GLenum face, GLenum name, GLint value);
void glMaterialfv(GLenum face, GLenum name, const GLfloat *values);
void glGetMaterialfv(GLenum face, GLenum name, GLfloat *values);
void glColorMaterial(GLenum face, GLenum mode);
void glShadeModel(GLenum mode);
void glFogf(GLenum name, GLfloat value);
void glFogi(GLenum name, GLint value);
void glFogfv(GLenum name, const GLfloat *values);
void glAlphaFunc(GLenum function, GLfloat reference);
void glClipPlane(GLenum plane, const GLdouble *equation);
void glTexEnvf(GLenum target, GLenum name, GLfloat value);
void glTexEnvi(GLenum target, GLenum name, GLint value);
void glTexEnvfv(GLenum target, GLenum name, const GLfloat *values);
void glTexGeni(GLenum coordinate, GLenum name, GLint value);
void glTexGenf(GLenum coordinate, GLenum name, GLfloat value);
void glTexGenfv(GLenum coordinate, GLenum name, const GLfloat *values);
void glTexGendv(GLenum coordinate, GLenum name, const GLdouble *values);

// MARK: Lists of what is to be done, and what is set for a while
GLuint glGenLists(GLsizei count);
void glDeleteLists(GLuint list, GLsizei count);
GLboolean glIsList(GLuint list);
void glNewList(GLuint list, GLenum mode);
void glEndList(void);
void glCallList(GLuint list);
void glCallLists(GLsizei count, GLenum type, const void *lists);
void glListBase(GLuint base);
void glPushAttrib(GLbitfield mask);
void glPopAttrib(void);

// MARK: What OpenGL ES has in another way
void glClearDepth(GLdouble depth);
void glDepthRange(GLdouble near, GLdouble far);
void glGetDoublev(GLenum name, GLdouble *values);
void glPointSize(GLfloat size);
void glPolygonMode(GLenum face, GLenum mode);
void glDrawBuffer(GLenum buffer);
void glBindFragDataLocation(GLuint program, GLuint color, const GLchar *name);     // where a shader says it itself, or 0
void *glMapBuffer(GLenum target, GLenum access);
void glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void *data);
void glGetTexImage(GLenum target, GLint level, GLenum format, GLenum type, void *pixels);
void glGetTexLevelParameteriv(GLenum target, GLint level, GLenum name, GLint *value);

#endif
