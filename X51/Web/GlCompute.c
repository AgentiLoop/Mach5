// Programs that only calculate (compute shaders): on Facet, or here, a group after another. All of a group go through the
// steps together, as many as there are lanes; if it has more, each part of it goes on to the next barrier and waits there.
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Together.h"

#define GROUPS_MOST 65535

typedef struct { Word (*registers)[LANES]; void *memory; ShaderState state; int isDone; } Part;

static void set(const Part *part, int to, int lane, uint32_t value) { if (to >= 0) part->registers[to][lane].u = value; }

// All that is calculated, and what each thread has for itself.
typedef struct {
    const GlProgram *program;
    const uint32_t *counts;
    uint64_t groupCount;
    Bound *bounds;
    int all, partCount, together, shareCount;       // all: lanes of a group; together: small groups that have nothing of their own go side by side
    struct { Part *parts; ShaderMemory memories[SHADER_STORAGES + 1]; } workers[WORKERS_MOST];
} Computing;
#define LANES_WORTH 4096                    // from so many on it is worth it to wake others

static void freeParts(Computing *computing, int worker) {
    Part *parts = computing->workers[worker].parts;
    for (int index = 0; parts && index < computing->partCount; index++) free(parts[index].memory);
    free(parts);
    free(computing->workers[worker].memories[SHADER_SHARED].words);
    memset(&computing->workers[worker], 0, sizeof computing->workers[worker]);
}

static int prepareParts(Computing *computing, int worker, const ShaderMemory *memories) { // 0: there is no memory
    const GlProgram *program = computing->program;
    const Shader *shader = program->shaders[0];
    const uint32_t *size = (const uint32_t *)shader->groupSize, *counts = computing->counts;
    int all = computing->all, partCount = computing->partCount, isRight = 1;
    Part *parts = computing->workers[worker].parts = calloc((size_t)partCount, sizeof *parts);
    memcpy(computing->workers[worker].memories, memories, sizeof computing->workers[worker].memories);
    computing->workers[worker].memories[SHADER_SHARED] = (ShaderMemory){ calloc((size_t)shader->sharedWords + 1, 4), (uint32_t)shader->sharedWords };
    if (!parts || !computing->workers[worker].memories[SHADER_SHARED].words) return 0;
    for (int index = 0; index < partCount && isRight; index++) {
        Part *part = &parts[index];
        part->registers = program->registers[0];
        if (index || worker) {
            part->memory = calloc((size_t)shader->registerCount * sizeof(Word[LANES]) + 64, 1);
            part->registers = (Word (*)[LANES])(void *)(((uintptr_t)part->memory + 63) & ~(uintptr_t)63);
            isRight = part->memory != NULL;
        }
        if (!isRight) break;
        if (part->memory) memcpy(part->registers, program->registers[0], (size_t)shader->registerCount * sizeof(Word[LANES]));
        for (int lane = 0; lane < LANES; lane++) {
            uint32_t inside = all <= LANES ? (uint32_t)(lane % all) : (uint32_t)(index * LANES + lane);
            set(part, shader->inGroup[0], lane, inside % size[0]);
            set(part, shader->inGroup[1], lane, inside / size[0] % size[1]);
            set(part, shader->inGroup[2], lane, inside / size[0] / size[1]);
            for (int axis = 0; axis < 3; axis++) set(part, shader->groupCounts[axis], lane, counts[axis]);
        }
    }
    return isRight;
}

static void computeShare(void *context, int share, int worker) {
    Computing *computing = context;
    const GlProgram *program = computing->program;
    const Shader *shader = program->shaders[0];
    const uint32_t *counts = computing->counts;
    const ShaderMemory *memories = computing->workers[worker].memories;
    Part *parts = computing->workers[worker].parts;
    int all = computing->all, partCount = computing->partCount, together = computing->together;
    uint64_t groupCount = computing->groupCount, steps = (groupCount + (uint64_t)together - 1) / (uint64_t)together;
    uint64_t begin = steps * (uint64_t)share / (uint64_t)computing->shareCount, end = steps * (uint64_t)(share + 1) / (uint64_t)computing->shareCount;
    for (uint64_t first = begin * (uint64_t)together; first < end * (uint64_t)together; first += (uint64_t)together) {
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
                parts[index].isDone = !runShaderPart(shader, program->uniforms[0], parts[index].registers, lookIntoTexture, computing->bounds, memories, partCount > 1 ? &parts[index].state : NULL);
                isWaiting |= !parts[index].isDone;
            }
        }
    }
}

static int computeHere(const GlProgram *program, const uint32_t counts[3], Bound *bounds, const ShaderMemory *memories) { // 0: there is no memory
    const Shader *shader = program->shaders[0];
    int all = shader->groupSize[0] * shader->groupSize[1] * shader->groupSize[2], isRight;
    Computing computing = { .program = program, .counts = counts, .groupCount = (uint64_t)counts[0] * counts[1] * counts[2], .bounds = bounds,
        .all = all, .partCount = (all + LANES - 1) / LANES, .together = shader->sharedWords || all > LANES ? 1 : LANES / all };
    int wanted = computing.groupCount * (uint64_t)all >= LANES_WORTH ? workerCount() : 1, workers = 0;
    while (workers < wanted && prepareParts(&computing, workers, memories)) workers++;
    isRight = workers > 0;
    computing.shareCount = workers < wanted || wanted == 1 ? 1 : 4 * workers;
    if (computing.shareCount > 1) doTogether(computeShare, &computing, computing.shareCount); else if (isRight) computeShare(&computing, 0, 0);
    for (int worker = 0; worker < WORKERS_MOST; worker++) freeParts(&computing, worker);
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
    if (!computeHere(program, counts, bounds, memories)) glFail(gl, GL_OUT_OF_MEMORY);
    free(bounds);
}
