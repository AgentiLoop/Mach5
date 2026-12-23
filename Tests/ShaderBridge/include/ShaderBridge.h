// What FacetTests need of X51/Web/Shader.h: a page's shader as steps, and its results by the processor.
#ifndef SHADER_BRIDGE_H
#define SHADER_BRIDGE_H
#include <stdint.h>
#define BRIDGE_LANES 64
typedef struct { void *shader; const char *problem; const void *steps; int stepCount, registerCount, uniformCount, resultCount; int results[4]; } BridgedShader;
BridgedShader bridgeShader(const char *text);       // of pixels, 3.00
// registers: BRIDGE_LANES for each. Before: with the numbers `value` at the first input; after: all done.
void bridgeStart(const BridgedShader *shader, const uint32_t *uniforms, const float *value, uint32_t *registers);
void bridgeRun(const BridgedShader *shader, const uint32_t *uniforms, uint32_t *registers);
void bridgeFree(BridgedShader *shader);
#endif
