// The Dreamcast's graphics chip, drawn by Facet3D: makes a picture of what the tile accelerator was told.
// What is transparent is sorted by pixels, as the chip does it; where that is so much that it would take too long, by triangles.
// Volumes shade what is solid; those for what is transparent are not looked at.
#ifndef POWERVR_H
#define POWERVR_H

#include "Dreamcast.h"
#include "Facet3D.h"

typedef struct PowerVR PowerVR;
PowerVR *pvrOpen(int scale, char *problem, size_t room);      // pictures of 640 x 480 points. NULL: `problem` says why
void pvrResize(PowerVR *chip, int width, int height, int scale);        // from the next picture on; any thread may say it
// PvrOriginal: 640 x 480 pixels, each a block where more are shown; PvrSmooth: of four for each pixel their middle; PvrDistant: textures have their smaller pictures where they are far away
// PvrPinned: where a program's scene is made for a wide picture (Dreamcast.isWide), its score and text keep their shape, at the sides that they are at
// PvrFog; PvrShadows: modifier volumes; PvrBumps: textures that say which way a surface looks; PvrAsides: pictures that are drawn into the texture memory, without which they are left out
enum { PvrOriginal = 1, PvrSmooth = 2, PvrDistant = 4, PvrPinned = 8, PvrFog = 16, PvrShadows = 32, PvrBumps = 64, PvrAsides = 128 };
void pvrOptions(PowerVR *chip, unsigned options);       // from the next picture on; any thread may say it
void pvrClose(PowerVR *chip);
void pvrDraw(Dreamcast *machine, void *chip);       // for Dreamcast.draw
Facet3D *pvrSpace(PowerVR *chip);                   // which has the pictures
#endif
