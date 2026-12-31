#include <string.h>
#include "AgxList.h"

void *takeAgx(AgxPiece *piece, uint32_t bytes, uint32_t step, uint64_t *seen) {
    uint32_t place = (piece->used + step - 1) / step * step;
    if (place > piece->room || bytes > piece->room - place) return NULL;
    piece->used = place + bytes;
    *seen = piece->seen + place;
    return piece->here + place;
}

static uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }
static uint32_t *putLong(uint32_t *to, uint64_t value) { to[0] = (uint32_t)value; to[1] = (uint32_t)(value >> 32); return to + 2; }
static uint32_t function(uint32_t which) { return which >= 0x200 && which <= 0x207 ? which - 0x200 : 7; }       // OpenGL's are in the same order
static uint32_t stencilChange(uint32_t which) {
    switch (which) { case 0: return 1; case 0x1E01: return 2; case 0x1E02: return 3; case 0x1E03: return 4; case 0x150A: return 5; case 0x8507: return 6; case 0x8508: return 7; default: return 0; }
}
static uint32_t textureGroups(const AgxProgram *program) { return program->textureCount > 8 ? 2 : 1; }
static uint32_t needs(const AgxProgram *program) { // how many registers of each kind there have to be
    uint32_t halves = (uint32_t)(program->code->firstNumber + program->code->boundCount) * 2, groups = (halves + 63) / 64;
    return (groups & 7) << 1 | textureGroups(program) << 4 | ((uint32_t)program->textureCount / 4 + 1) << 9 | 1u << 12;
}

// What has to be in the registers before a program begins, and where it is. How it is given is known by where that lies, in 64ths.
// A tile is of 32 x 32 pixels, or fewer if they would need more than 32 KB.
static int tileHeight(int bytes) { return bytes * 1024 < 32768 ? 32 : 16; }
static int tileWidth(int bytes) { return bytes * 512 < 32768 ? 32 : 16; }
uint32_t agxTileSettings(int pixelBytes, int samples) { int bytes = pixelBytes * samples; return (uint32_t)tileWidth(bytes) / 16 << 12 | (uint32_t)tileHeight(bytes) / 16 << 14 | (samples > 1 ? 2 : 0); }
static uint32_t tileMemory(int pixelBytes, int samples) {
    int bytes = pixelBytes * samples, wide = tileWidth(bytes), high = tileHeight(bytes);
    return 0x4D | 1 << 8 | (high == 32 ? 0x2Fu : wide == 32 ? 0x3F : 0x36) << 10 | (samples > 1 ? 2u : 0) << 16 | (uint32_t)pixelBytes / 8 << 20 | (uint32_t)(bytes * wide * high / 256) << 24;
}
static uint32_t *putInputs(uint32_t *to, const AgxProgram *program) {
    uint32_t words = (uint32_t)(program->code->firstNumber + program->code->boundCount);
    if (program->textureCount) to = putLong(to, 0xDD | (uint64_t)program->textureCount << 20 | program->textures >> 3 << 27);
    if (program->textureCount && program->samplers) to = putLong(to, 0x9D | (uint64_t)(program->textureCount + 1) << 20 | program->samplers >> 3 << 27);
    for (uint32_t word = 0; word < words; word += 32) {
        uint32_t count = words - word < 32 ? words - word : 32, half = word * 2;
        to = putLong(to, (half < 256 ? 0x1D : 0x3D) | (uint64_t)(half & 255) << 8 | (uint64_t)(count * 2 & 63) << 20 | (program->numbers + word * 4) >> 2 << 26);
    }
    return to;
}

static uint64_t putProgram(const AgxProgram *program, int isPixels, int pixelBytes, int samples, AgxPiece *programs) {
    uint64_t seen;
    const AgxCode *code = program->code;
    uint32_t *to = takeAgx(programs, 128, 64, &seen), *start = to;
    if (!to) return 0;
    to = putInputs(to, program);
    *to++ = isPixels ? tileMemory(pixelBytes, samples) : 0x0000904D;
    uint32_t place = (uint32_t)program->place, registers = (uint32_t)(code->registerCount * 2 + 7) / 8 + 1;
    uint16_t halves[8];
    int count = 0;
    halves[count++] = isPixels ? 0x080D : 0x0C0D;
    halves[count++] = (uint16_t)place;
    halves[count++] = (uint16_t)(place >> 16);
    uint32_t said = 0x0100008D | (registers >= 32 ? 0 : registers) << 8 | (isPixels ? 1u << 13 : 0);
    halves[count++] = (uint16_t)said;
    halves[count++] = (uint16_t)(said >> 16);
    if (isPixels) {
        said = 0x0002F258 | (code->discards || code->writesDepth ? 0 : 1u << 8);
        halves[count++] = (uint16_t)said;
        halves[count++] = (uint16_t)(said >> 16);
    }
    halves[count++] = 0x0088;
    memcpy(to, halves, (size_t)count * 2);
    memset((uint8_t *)to + count * 2, 0, (size_t)(128 - ((uint8_t *)to - (uint8_t *)start) - count * 2));
    return seen;
}

// How the numbers of the corners go over to the pixels.
static uint64_t putLinks(const AgxDrawing *drawing, AgxPiece *programs, uint32_t *bindingCount) {
    const AgxCode *code = drawing->pixels.code;
    uint64_t seen;
    uint32_t count = 0, links = (uint32_t)code->linkCount, *to = takeAgx(programs, (links + 4) * 4 + 4, 64, &seen);
    if (!to) return 0;
    uint32_t registers = 1 + links + (code->pointLink >= 0 ? 2 : 0) + (code->depthLink >= 0), first = 1 + (code->depthLink >= 0);      // the depth comes before the links
    to[0] = (first + links) | registers << 8;
    to[++count] = 3 << 2;               // 1 / w
    for (uint32_t link = 0; link < links; link++) to[++count] = (drawing->isFlat[link] ? 2u : 7) << 2 | (first + link) << 8 | (1 + link) << 16;
    if (code->pointLink >= 0) to[++count] = 1 | 3 << 2 | 2 << 5 | (uint32_t)code->pointLink << 16;
    if (code->depthLink >= 0) to[++count] = 3 << 2 | 1 << 5 | 1 << 8 | (uint32_t)code->depthLink << 16;
    *bindingCount = count;
    return seen;
}

static uint32_t *addState(uint32_t *to, const uint32_t *words, uint32_t count, AgxPiece *data) {
    uint64_t seen;
    void *state = takeAgx(data, count * 4, 64, &seen);
    if (!state) return NULL;
    memcpy(state, words, count * 4);
    to[0] = (uint32_t)(seen >> 32) | count << 8;
    to[1] = (uint32_t)seen;
    return to + 2;
}

uint32_t *beginAgxList(uint32_t *to, AgxPiece *data) {
    static const uint32_t state[] = { 0x16010000, 0x2EDBE6FF, 0, 0, 0, 0 };         // the least w there can be, and what is always 0
    to[0] = 1u << 29 | 1 << 3;          // programs may be others than before
    return addState(to + 1, state, 6, data);
}

uint32_t *addAgxDrawing(uint32_t *to, const AgxDrawing *drawing, AgxPiece *programs, AgxPiece *data) {
    uint32_t bindings = 0, words[48], *next = words, flat = 0, links = (uint32_t)drawing->corners.code->linkCount;
    const AgxCode *pixels = drawing->pixels.code;
    uint64_t corners = putProgram(&drawing->corners, 0, 0, 1, programs), pixelsPlace = putProgram(&drawing->pixels, 1, drawing->pixelBytes ? drawing->pixelBytes : 8, drawing->samples, programs), linksPlace = putLinks(drawing, programs, &bindings);
    if (!corners || !pixelsPlace || !linksPlace) return NULL;
    for (uint32_t link = 0; link < links; link++) flat += drawing->isFlat[link] != 0;
    int isTriangles = drawing->mode >= 4, passes = (pixels->discards || pixels->writesDepth ? 2 : 0) | (pixels->readsTile || drawing->isPartly);
    uint32_t outputs = (uint32_t)drawing->corners.code->outputCount;

    *to++ = 2u << 29 | 0x2E;
    *to++ = needs(&drawing->corners);
    *to++ = (uint32_t)corners;
    *to++ = outputs | outputs << 8;
    *to++ = 2;                          // what is the same everywhere is that of the last corner
    *to++ = 0;                          // two words at a time

    *next++ = 0x09EE00FF | 0xD00;
    uint32_t control = 1 << 9 | (uint32_t)(drawing->cutsArea != 0) << 16 | (uint32_t)(drawing->isBiased != 0) << 17 | (drawing->hasStencil ? 3u << 18 : 0);
    *next++ = control;
    *next++ = 1 << 9 | (uint32_t)passes << 29 | (drawing->seesColor ? 0 : 1u << 21);
    uint32_t depth = function((uint32_t)drawing->depthFunction) << 24, still = drawing->writesDepth ? 0 : 1u << 21, object = isTriangles ? 0 : drawing->mode ? 1 : 2;
    for (int side = 0; side < 2; side++) {
        const AgxStencil *stencil = &drawing->stencils[side];
        *next++ = depth | still | 0xF00 | (drawing->hasStencil ? stencil->reference & 255 : 0);
        *next++ = depth | still | (pixels->writesDepth ? 0 : 3u << 22) | object << 28;
        *next++ = drawing->hasStencil ? (stencil->writes & 255) | (stencil->reads & 255) << 8 | stencilChange(stencil->passes) << 16 | stencilChange(stencil->depthFails) << 19 | stencilChange(stencil->fails) << 22 | function(stencil->function) << 25 : 0x0E00FFFF;
    }
    *next++ = drawing->scissor | drawing->bias << 16;
    *next++ = 1u << 31 | ((drawing->width + 31) / 32 - 1);
    *next++ = (drawing->height + 31) / 32 - 1;
    *next++ = 0;
    for (int axis = 0; axis < 2; axis++) { *next++ = bitsOf(drawing->viewport[axis]); *next++ = bitsOf(drawing->viewport[2 + axis]); }
    *next++ = bitsOf(drawing->depthMiddle);
    *next++ = bitsOf(drawing->depthHalf);
    *next++ = 1u << 16 | (uint32_t)(drawing->hasPointSize != 0) << 18 | (uint32_t)(pixels->depthLink >= 0) << 21;
    *next++ = (links - flat) | flat << 8;
    *next++ = 0;
    *next++ = (uint32_t)drawing->culls | 3 << 7 | 1 << 10 | (uint32_t)(drawing->isFrontRight == 0) << 16;
    *next++ = 1 << 5;
    *next++ = needs(&drawing->pixels) | bindings << 16;
    *next++ = (uint32_t)pixelsPlace;
    *next++ = (uint32_t)linksPlace;
    *next++ = 0;
    *next++ = 0;
    *next++ = outputs;
    if (!(to = addState(to, words, (uint32_t)(next - words), data))) return NULL;

    if (drawing->breaks) { *to++ = 2u << 29 | 1; *to++ = drawing->breakIndex; }
    static const uint8_t shapes[] = { 0, 1, 5, 3, 6, 9, 11 };
    *to++ = 3u << 29 | (uint32_t)shapes[drawing->mode > 6 ? 4 : drawing->mode] << 8 | 7u << 22 | (drawing->elementBytes ? 3u << 20 | (uint32_t)(drawing->elementBytes / 2) << 17 | (uint32_t)(drawing->elements >> 32) | (uint32_t)(drawing->breaks != 0) << 16 : 0);
    if (drawing->elementBytes) *to++ = (uint32_t)drawing->elements;
    *to++ = drawing->count;
    *to++ = drawing->copies;
    *to++ = drawing->first;
    if (drawing->elementBytes) *to++ = (drawing->elementsBytes + 3) / 4;       // four words, or six: they come two at a time
    return to;
}

uint64_t putAgxTileProgram(const AgxProgram *program, int pixelBytes, int samples, int isEnd, AgxPiece *programs, uint32_t *need) {
    uint64_t seen;
    uint32_t place = (uint32_t)program->place, registers = (uint32_t)(program->code->registerCount * 2 + 7) / 8, *to = takeAgx(programs, 128, 64, &seen), words = (uint32_t)(program->code->firstNumber + program->code->boundCount);
    if (!to) return 0;
    memset(to, 0, 128);
    to = putInputs(to, program);
    *to++ = tileMemory(pixelBytes, samples);
    const uint16_t halves[] = { 0x000D, (uint16_t)place, (uint16_t)(place >> 16), (uint16_t)(0x8D | registers << 8), 0, 0x0088 };
    memcpy(to, halves, sizeof halves);
    *need = (isEnd ? 0 : 0xFFFF0000u) | 1u << 12 | (program->textureCount && !isEnd ? (uint32_t)program->textureCount / 4 + 1 : 0) << 9 | textureGroups(program) << 4 | (words ? (words * 2 + 63) / 64 : 1) << 1;
    return seen;
}

uint32_t *endAgxList(uint32_t *to) { to[0] = 6u << 29; to[1] = 0; return to + 2; }
