// Shaders as Facet has them (FacetShader.c).
#ifndef FACET_SHADER_H
#define FACET_SHADER_H

#include "Shader.h"
#include "Facet.h"

int unitOf(const Shader *shader, int index);        // which of the textures of a draw a look goes into; images are counted by themselves
// Puts what belongs to one of the two into `memory` from `*used` on, for which there is room. sources: for each number that comes to a
// pixel, which one of a corner it is, or -1. 0: Facet cannot have it.
int describeShader(const Shader *const shaders[2], const int *sources, int side, uint8_t *memory, uint32_t *used, FacetShader *to);

#endif
