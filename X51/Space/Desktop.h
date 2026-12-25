// What Calls.c, which has the functions of OpenGL ES, and Desktop.c, which has those of desktop OpenGL, have of each other.
#ifndef DESKTOP_H
#define DESKTOP_H

#include "Gl.h"

typedef struct Desktop Desktop;
Desktop *openDesktop(Gl *gl);       // every space has one, as drawing from a program's own memory goes through it too; NULL: there is no room
void closeDesktop(Desktop *desktop);
void useDesktop(Desktop *desktop);

// All drawing of programs. type 0: the corners in their order; indices: in the buffer that is bound, or else in memory.
void drawSpace(int mode, int first, int count, int type, const void *indices, int copies, int base);

// Where a list is being made, a function notes itself, to be played by `play` later. 1: that is all it has to do now.
int noteCall(void (*play)(const Word *words), const Word *words, int count);
#define NOTE(play, ...) do { const Word noted[] = { __VA_ARGS__ }; if (noteCall(play, noted, (int)(sizeof noted / sizeof noted[0]))) return; } while (0)

int turnDesktop(int what, int isOn);                    // 0: it is not known
int isDesktopOn(int what);
int isDesktopSwitch(int what);
int desktopState(int what, double *to);                 // how many numbers, at most 16; 0: it is not known
void giveAttribute(int slot, const float four[4]);
int insideFor(int inside);                              // which format of a texture's inside is used for one that is only on the desktop
// Pixels in an order OpenGL ES does not know, as GL_RGBA and bytes without gaps, to be freed; NULL: they are not of those.
uint8_t *orderedPixels(const Gl *gl, int format, int type, int width, int height, int depth, const uint8_t *bytes, size_t length);
int isOrdered(int format, int type);                    // whether they are
void placeOrdered(const Gl *gl, int format, int type, int width, int height, const uint8_t *from, uint8_t *to);    // and the other way

#endif
