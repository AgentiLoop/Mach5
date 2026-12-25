// What Space.c, which knows surfaces, and Calls.c, which has the gl functions, have of each other.
#ifndef CORE_H
#define CORE_H

#include <stdint.h>

typedef struct Core Core;
Core *openCore(unsigned options, int width, int height, uint32_t *pixels);      // in pixels, whose rows have no gaps; NULL: there is no room
int sizeCore(Core *core, int width, int height, uint32_t *pixels);              // 0: there is no room; then it has to get another size
void useCore(Core *core);
void showCore(Core *core);          // puts the picture into the pixels
void closeCore(Core *core);

#endif
