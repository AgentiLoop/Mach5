// Drawing in space for a program with windows: pictures made with OpenGL ES 3.0 (GLES3/gl3.h) or desktop OpenGL (GL/gl.h), which
// go into a window like any other surface. The computer's part for it draws them, where there is one: Facet, or the Raspberry Pi 5's GPU;
// otherwise the processor does. A program sees no difference but the time.
//
//   Space *space = createSpace(320, 200, displayScale, SpaceDepth | SpaceSmooth);
//   ... glClear, glDrawArrays ...
//   placeSurface(X51DrawCopy, showSpace(space), &window->surface, 0, 0);
//
// /System/Examples/Cube.c is a whole program, and Gears.c one with desktop OpenGL.
#ifndef SPACE_H
#define SPACE_H

#include "Drawing.h"

typedef struct Space Space;
enum {
    SpaceDepth = 1, SpaceStencil = 2,
    SpaceSmooth = 4,            // edges are smoothed: four samples to a pixel
    SpaceSeeThrough = 8,        // it has alpha, by which its colors are weakened already: for X51DrawBlend
    SpaceKept = 16,             // what was shown is still there for the next picture; otherwise that begins empty
    SpaceDesktop = 32           // it is desktop OpenGL (GL/gl.h): with glBegin, matrices, lights and lists, and the shaders that go with it
};

// In points, with so many pixels to one. The gl functions are about it from then on. NULL: there is no room.
Space *createSpace(int width, int height, int scale, unsigned options);
void useSpace(Space *space);        // which one the gl functions are about; NULL: none, and they do nothing
// 0: there is no room, and it stays as it was. What was drawn is gone. glViewport is not changed by it.
int sizeSpace(Space *space, int width, int height, int scale);
// The picture as it is now, finished. The surface is the space's own, and as it is until the next showSpace, sizeSpace or releaseSpace.
const Surface *showSpace(Space *space);
void releaseSpace(Space *space);    // with all that was made in it

#endif
