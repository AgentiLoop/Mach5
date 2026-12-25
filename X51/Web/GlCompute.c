// Programs that only calculate (compute shaders): on Facet, or here, a group after another. All of a group go through the
// steps together, as many as there are lanes; if it has more, each part of it goes on to the next barrier and waits there.
#include <stdlib.h>
#include <string.h>
#include "Gl.h"

#define GROUPS_MOST 65535

typedef struct { Word (*registers)[LANES]; void *memory; ShaderState state; int isDone; } Part;

static void set(const Part *part, int to, int lane, uint32_t value) { if (to >= 0) part->registers[to][lane].u = value; }

static int computeHere(Gl *gl, GlProgram *program, const uint32_t counts[3], Bound *bounds, const ShaderMemory *memories) { // 0: there is no memory
    const Shader *shader = program->shaders[0];
    const uint32_t *size = (const uint32_t *)shader->groupSize;
    int all = (int)(size[0] * size[1] * size[2]), partCount = (all + LANES - 1) / LANES, together = shader->sharedWords || all > LANES ? 1 : LANES / all, isRight = 1;    // together: small groups that have nothing of their own go side by side
    uint64_t groupCount = (uint64_t)counts[0] * counts[1] * counts[2];
    Part *parts = calloc((size_t)partCount, sizeof *parts);
    if (!parts) return 0;
    for (int index = 0; index < partCount && isRight; index++) {
        Part *part = &parts[index];
        part->registers = program->registers[0];
        if (index) {
            part->memory = calloc((size_t)shader->registerCount * sizeof(Word[LANES]) + 64, 1);
            part->registers = (Word (*)[LANES])(void *)(((uintptr_t)part->memory + 63) & ~(uintptr_t)63);
            isRight = part->memory != NULL;
        }
        if (!isRight) break;
        prepareShader(shader, program->uniforms[0], program->same[0], part->registers);
        for (int lane = 0; lane < LANES; lane++) {
            uint32_t inside = all <= LANES ? (uint32_t)(lane % all) : (uint32_t)(index * LANES + lane);
            set(part, shader->inGroup[0], lane, inside % size[0]);
            set(part, shader->inGroup[1], lane, inside / size[0] % size[1]);
            set(part, shader->inGroup[2], lane, inside / size[0] / size[1]);
            for (int axis = 0; axis < 3; axis++) set(part, shader->groupCounts[axis], lane, counts[axis]);
        }
    }
    for (uint64_t first = 0; first < groupCount && isRight; first += (uint64_t)together) {
        for (int index = 0; index < partCount; index++) {
            Part *part = &parts[index];
            for (int lane = 0; lane < LANES; lane++) {
                uint64_t group = first + (all <= LANES ? (uint64_t)(lane / all) : 0);
                int isThere = all <= LANES ? lane / all < together && group < groupCount : index * LANES + lane < all;
                if (!isThere) group = first;
                set(part, shader->group[0], lane, (uint32_t)(group % counts[0]));
                set(part, shader->group[1], lane, (uint32_t)(group / counts[0] % counts[1]));
                set(part, shader->group[2], lane, (uint32_t)(group / counts[0] / counts[1]));
                set(part, shader->isThere, lane, isThere ? 0xFFFFFFFF : 0);
            }
            part->state = (ShaderState){ NULL, 0 };
            part->isDone = 0;
        }
        if (shader->sharedWords) memset(memories[SHADER_SHARED].words, 0, (size_t)shader->sharedWords * 4);
        for (int isWaiting = 1; isWaiting;) {
            isWaiting = 0;
            for (int index = 0; index < partCount; index++) if (!parts[index].isDone) {
                parts[index].isDone = !runShaderPart(shader, program->uniforms[0], parts[index].registers, lookIntoTexture, bounds, memories, partCount > 1 ? &parts[index].state : NULL);
                isWaiting |= !parts[index].isDone;
            }
        }
    }
    for (int index = 0; index < partCount; index++) free(parts[index].memory);
    free(parts);
    if (!isRight) glFail(gl, GL_OUT_OF_MEMORY);
    return isRight;
}

void computeGl(Gl *gl, const uint32_t counts[3]) {
    GlProgram *program = gl->program;
    if (!program || !program->isLinked || !program->shaders[0]->isCompute) { glFail(gl, GL_INVALID_OPERATION); return; }
    for (int axis = 0; axis < 3; axis++) if (counts[axis] > GROUPS_MOST) { glFail(gl, GL_INVALID_VALUE); return; }
    if (!counts[0] || !counts[1] || !counts[2]) return;
    const Shader *shader = program->shaders[0];
    loadBlocks(gl, program);
    Bound *bounds = boundsFor(gl, program, 0);
    if (!bounds) { glFail(gl, GL_OUT_OF_MEMORY); return; }
    prepareShader(shader, program->uniforms[0], program->same[0], program->registers[0]);
    if (computeOnCard(gl, counts, bounds)) { free(bounds); return; }
    ShaderMemory memories[SHADER_STORAGES + 1] = { { NULL, 0 } };
    for (int index = 0; index < shader->storageCount; index++) {
        const GlPart *part = storageOf(gl, shader, index);
        if (!part || !part->buffer || part->offset >= part->buffer->length) continue;
        size_t length = part->buffer->length - part->offset;
        useBufferHere(part->buffer, shader->storages[index].isWritten);
        memories[index] = (ShaderMemory){ (uint32_t *)(void *)(part->buffer->bytes + part->offset), (uint32_t)((part->size && part->size < length ? part->size : length) / 4) };
    }
    for (int index = 0; index < shader->textureCount; index++) if (bounds[index].isReady) useTextureHere((GlTexture *)bounds[index].texture, shader->textures[index].kind == LookPut);
    uint32_t *shared = calloc((size_t)shader->sharedWords + 1, 4);
    memories[SHADER_SHARED] = (ShaderMemory){ shared, (uint32_t)shader->sharedWords };
    if (shared) computeHere(gl, program, counts, bounds, memories); else glFail(gl, GL_OUT_OF_MEMORY);
    free(shared);
    free(bounds);
}
