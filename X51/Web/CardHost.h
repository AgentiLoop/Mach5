// How GlCard.c gets at Facet, the computer's part that draws in space: Main.c has it from the
// kernel, and where nobody sets cardHost everything is drawn by the processor.
#ifndef CARD_HOST_H
#define CARD_HOST_H

#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint8_t *memory;                // for commands and what belongs to them; there once it is open
    size_t size;
    int (*open)(void);              // 0: there is none
    int (*run)(uint32_t byteCount, uint32_t commandBytes);      // 0: something was not done
} CardHost;
extern const CardHost *cardHost;

#endif
