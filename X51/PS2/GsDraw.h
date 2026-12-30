// What the Graphics Synthesizer draws, by Facet3D. Its pictures and depths stay with the GPU, with more pixels than the PlayStation has,
// and are only brought back into the Graphics Synthesizer's memory where a program wants something else with them.
#ifndef GSDRAW_H
#define GSDRAW_H

#include <stddef.h>
#include "Facet3D.h"
#include "Gs.h"

typedef struct GsDraw GsDraw;
GsDraw *gsDrawOpen(Gs *gs, int width, int height, int scale, char *problem, size_t room);       // it is the drawer of `gs` from then on. NULL: `problem` says why
void gsDrawClose(GsDraw *drawer);
void gsDrawResize(GsDraw *drawer, int width, int height, int scale);        // from the next picture on; any thread may say it
void gsDrawOptions(GsDraw *drawer, int isOriginal);     // as many pixels as the PlayStation has; from the next picture on
Facet3D *gsDrawSpace(GsDraw *drawer);                   // which has the pictures
void gsDrawSettle(GsDraw *drawer);                      // all that was drawn is in the memory, too
typedef struct { uint32_t brought, loaded, decoded, inexact; } GsDrawReport;    // pictures that were brought back and taken from the memory, textures that were read, draws with something that is only nearly right
GsDrawReport gsDrawReport(const GsDraw *drawer);
#endif
