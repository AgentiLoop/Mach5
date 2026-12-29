// Shaders as Facet has them: what WebGL (GlCard.c) and Facet3D tell it of those that Shader.c has read.
#include <stdlib.h>
#include <string.h>
#include "FacetShader.h"
#include "CardHost.h"

const CardHost *cardHost;           // NULL: there is none

static int32_t put(uint8_t *memory, uint32_t *used, const void *from, size_t byteCount) {
    uint32_t place = (*used + 15) / 16 * 16;
    if (byteCount) memcpy(memory + place, from, byteCount);
    *used = place + (uint32_t)byteCount;
    return (int32_t)place;
}

// Which of the textures of a draw a look goes into: those of one uniform that are looked at the same way. Images are counted by themselves.
int unitOf(const Shader *shader, int index) {
    int count = 0;
    for (int one = 0; one <= index; one++) {
        const TextureUse *use = &shader->textures[one];
        int same = 0;
        if (isImageLook(use->kind) != isImageLook(shader->textures[index].kind)) continue;
        while (same < one && !(isImageLook(shader->textures[same].kind) == isImageLook(use->kind) && shader->textures[same].slot == use->slot && shader->textures[same].shape == use->shape && shader->textures[same].isShadow == use->isShadow && shader->textures[same].isWhole == use->isWhole)) same++;
        if (same == one) { if (one == index) return count; count++; } else if (one == index) return unitOf(shader, same);
    }
    return count;
}

int describeShader(const Shader *const shaders[2], const int *sources, int side, uint8_t *memory, uint32_t *used, FacetShader *to) {
    const Shader *shader = shaders[side], *pixel = shaders[1];
    int links = 0, tables = 0;
    for (int index = 0; index < pixel->inputWords; index++) links += pixel->inputRegisters[index] >= 0;
    size_t bytes = (size_t)(shader->spreadCount * 2 + links) * 4 + (size_t)shader->textureCount * sizeof(FacetLook);
    int constantCount = shader->sameCount - shader->beforeCount;
    int32_t *table = malloc(bytes + 4);
    if (!table || links > 124) { free(table); return 0; }
    for (int index = 0; index < shader->spreadCount; index++) { table[tables++] = shader->spread[index].same; table[tables++] = shader->spread[index].to; }
    for (int index = 0; index < pixel->inputWords; index++) if (pixel->inputRegisters[index] >= 0) table[tables++] = side ? pixel->inputRegisters[index] : sources[index] >= 0 ? shader->outputRegisters[sources[index]] : -1;
    for (int index = 0; index < shader->textureCount; index++) {
        const TextureUse *use = &shader->textures[index];
        FacetLook look = { .unit = unitOf(shader, index), .shape = (int32_t)use->shape, .kind = (int32_t)use->kind, .isShadow = use->isShadow, .hasBias = isImageLook(use->kind) ? use->format : use->hasBias, .isWhole = use->isWhole, .level = use->level };
        if (look.unit >= (isImageLook(use->kind) ? FACET_IMAGES : FACET_TEXTURES)) { free(table); return 0; }
        for (int one = 0; one < 4; one++) { look.place[one] = use->place[one]; look.to[one] = use->to[one]; }
        for (int one = 0; one < 6; one++) look.slopes[one] = use->slopes[one];
        for (int one = 0; one < 3; one++) look.offset[one] = use->offset[one];
        memcpy((char *)(table + tables) + (size_t)index * sizeof look, &look, sizeof look);
    }
    *to = (FacetShader){ .steps = put(memory, used, shader->steps, (size_t)shader->stepCount * sizeof(Step)), .stepCount = shader->stepCount, .registerCount = shader->registerCount, .uniformCount = shader->uniformWords, .sameCount = shader->sameCount,
        .tables = put(memory, used, table, bytes), .spreadCount = shader->spreadCount, .linkCount = links, .lookCount = shader->textureCount, .pointSize = shader->pointSize, .depth = side ? shader->depth : -1, .discarded = shader->discarded,
        .isFront = shader->isFront, .pointPlace = { shader->pointPlace[0], shader->pointPlace[1] }, .number = shader->number, .instance = shader->instance,
        .constants = put(memory, used, shader->sameStart, (size_t)constantCount * 4), .constantCount = constantCount };
    for (int axis = 0; axis < 4; axis++) { to->place[axis] = shader->place[axis]; to->fragPlace[axis] = shader->fragPlace[axis]; }
    for (int index = 0; index < FACET_COLORS * 4; index++) to->outputs[index] = side && index < shader->outputWords ? shader->outputRegisters[index] : -1;
    free(table);
    return 1;
}
