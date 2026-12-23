#include <stdlib.h>
#include <string.h>
#include "ShaderBridge.h"
#include "Shader.h"

BridgedShader bridgeShader(const char *text) {
    Shader *shader = readShader(text, 1, 1);
    BridgedShader made = { .shader = shader, .problem = shader->problem };
    if (shader->problem) return made;
    made.steps = shader->steps; made.stepCount = shader->stepCount; made.registerCount = shader->registerCount; made.uniformCount = shader->uniformWords;
    for (int index = 0; index < 4 && index < shader->outputWords; index++) if (shader->outputRegisters[index] >= 0) made.results[made.resultCount++] = shader->outputRegisters[index];
    return made;
}

void bridgeStart(const BridgedShader *from, const uint32_t *uniforms, const float *value, uint32_t *registers) {
    const Shader *shader = from->shader;
    Word *same = calloc((size_t)shader->sameCount + 1, sizeof *same);
    memset(registers, 0, (size_t)shader->registerCount * sizeof(Word[LANES]));
    prepareShader(shader, (const Word *)uniforms, same, (Word (*)[LANES])registers);
    free(same);
    for (int index = 0; index < shader->inputWords; index++) if (shader->inputRegisters[index] >= 0) memcpy(registers + shader->inputRegisters[index] * LANES, value + index * LANES, LANES * 4);
}

static void lookNowhere(void *context, const TextureUse *use, Word (*registers)[LANES], const Word *uniforms) { (void)context; (void)use; (void)registers; (void)uniforms; }
void bridgeRun(const BridgedShader *from, const uint32_t *uniforms, uint32_t *registers) { runShader(from->shader, (const Word *)uniforms, (Word (*)[LANES])registers, lookNowhere, NULL); }
void bridgeFree(BridgedShader *shader) { freeShader(shader->shader); shader->shader = NULL; }
