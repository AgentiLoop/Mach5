// A drawer for the Graphics Synthesizer that is slow and does it in its memory, pixel by pixel: what others are compared with.
#ifndef RASTER_H
#define RASTER_H
#include "Gs.h"
void rasterOpen(Gs *gs);
int rasterShow(Gs *gs, uint32_t *colors, int most, int *width, int *height);       // what is on the screen; how many circuits are on
#endif
