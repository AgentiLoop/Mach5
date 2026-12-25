// The functions beside desktop OpenGL (GL/gl.h) that programs use most.
#ifndef GL_GLU_H
#define GL_GLU_H

#include <GL/gl.h>

void gluPerspective(GLdouble angle, GLdouble ratio, GLdouble near, GLdouble far);       // angle: from top to bottom, in degrees
void gluLookAt(GLdouble eyeX, GLdouble eyeY, GLdouble eyeZ, GLdouble toX, GLdouble toY, GLdouble toZ, GLdouble upX, GLdouble upY, GLdouble upZ);
void gluOrtho2D(GLdouble left, GLdouble right, GLdouble bottom, GLdouble top);
GLint gluProject(GLdouble x, GLdouble y, GLdouble z, const GLdouble *modelview, const GLdouble *projection, const GLint *viewport, GLdouble *windowX, GLdouble *windowY, GLdouble *windowZ);
GLint gluUnProject(GLdouble windowX, GLdouble windowY, GLdouble windowZ, const GLdouble *modelview, const GLdouble *projection, const GLint *viewport, GLdouble *x, GLdouble *y, GLdouble *z);
GLint gluBuild2DMipmaps(GLenum target, GLint inside, GLsizei width, GLsizei height, GLenum format, GLenum type, const void *pixels);     // 0, or an error
const GLubyte *gluErrorString(GLenum error);

#endif
