// Pictures drawn in space, as surfaces.
#include <stdlib.h>
#include "Space.h"
#include "Core.h"

struct Space { Core *core; Surface surface; };

Space *createSpace(int width, int height, int scale, unsigned options) {
    if (width < 1 || height < 1 || scale < 1) return NULL;
    Space *space = calloc(1, sizeof *space);
    if (!space) return NULL;
    space->surface = createSurfaceAt(width, height, 4, scale);
    if (space->surface.memory) space->core = openCore(options, width * scale, height * scale, space->surface.memory);
    if (!space->core) { releaseSurface(&space->surface); free(space); return NULL; }
    useSpace(space);
    return space;
}

void useSpace(Space *space) { useCore(space ? space->core : NULL); }

int sizeSpace(Space *space, int width, int height, int scale) {
    if (width < 1 || height < 1 || scale < 1) return 0;
    if (width == space->surface.width && height == space->surface.height && scale == space->surface.scale) return 1;
    Surface fresh = createSurfaceAt(width, height, 4, scale), *old = &space->surface;
    if (!fresh.memory) return 0;
    finishDrawing();                // something may still be drawn with the old one
    if (!sizeCore(space->core, width * scale, height * scale, fresh.memory)) {
        sizeCore(space->core, old->width * old->scale, old->height * old->scale, old->memory);
        releaseSurface(&fresh);
        return 0;
    }
    releaseSurface(old);
    *old = fresh;
    return 1;
}

const Surface *showSpace(Space *space) {
    finishDrawing();                // the same, with the picture before
    showCore(space->core);
    return &space->surface;
}

void releaseSpace(Space *space) {
    if (!space) return;
    finishDrawing();
    closeCore(space->core);
    releaseSurface(&space->surface);
    free(space);
}
