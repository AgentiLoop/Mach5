// Whether the shaders GpuCode.c writes for the Raspberry Pi 5's GPU give what ShaderRun.c gives on a processor. Runs on
// the Mac; Tests/gpu.sh takes the drawings to a Pi and brings the results back.
//
//   gpushaders make FILE      what is to be written to /dev/gpujob (Gpu/gpu.c)
//   gpushaders check FILE     compares what was read from there
//   gpushaders words          the instructions alone, one to a line, for a disassembler
// With a file of shaders after that, one to a line, those are tried instead of the ones here. A line with @ and a path:
// the whole shader for pixels that is there, as Three.js makes them.
//   gpushaders translate CORNERS PIXELS     only whether two whole shaders can be translated, and how long they become
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "GpuCode.h"
#include "GpuTexture.h"
#include "../Web/GlDraw.c"             // its lookIntoTexture() says what a texture has to give

#define FIRST_ADDRESS 0x00100000u
#define PAGE 4096u
#define ARENA (16u << 20)
#define TILES_BYTES (512u << 10)
#define STATES_BYTES (64u << 10)
#define WIDTH 16
#define HEIGHT 4                        // 64 pixels: the lanes of ShaderRun.c
#define PICTURE_BYTES (WIDTH * HEIGHT * 16)
#define LIMIT 100                       // of gpu.c

static uint8_t arena[ARENA];
static uint32_t used = PAGE;            // of it
typedef struct { uint32_t sortStart, sortEnd, tiles, tilesBytes, states, listStart, listEnd, status, microseconds, unused[1]; } Task;    // as in gpu.c
typedef struct { uint32_t mark, count, results, resultBytes, version, errors, unused[2]; Task drawings[LIMIT]; } Job;
_Static_assert(sizeof(Job) <= PAGE, "one page");
static Job *job = (Job *)arena;

static uint32_t take(uint32_t bytes, uint32_t step) { // an address of the GPU's
    used = (used + step - 1) / step * step;
    uint32_t place = used;
    used += bytes;
    if (used > ARENA) { fprintf(stderr, "too much for one job\n"); exit(1); }
    return FIRST_ADDRESS + place;
}
static uint8_t *at(uint32_t address) { return arena + (address - FIRST_ADDRESS); }
static uint32_t putBytes(const void *bytes, uint32_t count, uint32_t step) { uint32_t place = take(count, step); memcpy(at(place), bytes, count); return place; }

// MARK: - Lists of commands: a byte that says which, and numbers of so many bits

static uint8_t *command;
static uint32_t listEnd;
static void begin(uint32_t code, uint32_t bytes) { command = at(listEnd); memset(command, 0, bytes); command[0] = (uint8_t)code; listEnd += bytes; used = listEnd - FIRST_ADDRESS; }
static void bits(uint32_t first, uint32_t width, uint32_t value) { for (uint32_t bit = 0; bit < width; bit++) if (value >> bit & 1) command[1 + (first + bit) / 8] |= (uint8_t)(1u << (first + bit) % 8); }
static uint32_t bitsOf(float value) { uint32_t word; memcpy(&word, &value, 4); return word; }

// MARK: - Textures: of every shape and format, some of them so large that they lie in columns

typedef struct {
    const char *name;
    enum SamplerShape shape;
    int width, height, depth, levels;       // depth: also how many layers
    enum Store store;
    enum GpuFormat format;
    int isCurved, minimum, magnified, wrap[3], compareFunction;
    GlTexture texture;
    uint32_t state, sampler;                // where the GPU finds what is said about it
} Sample;
static Sample samples[] = {
    { "a", SamplerFlat, 37, 21, 1, 6, StoreBytes, GpuBytes, 0, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, { GL_REPEAT, GL_MIRRORED_REPEAT, GL_REPEAT }, GL_LEQUAL },
    { "b", SamplerCube, 16, 16, 1, 5, StoreBytes, GpuBytes, 0, GL_LINEAR_MIPMAP_LINEAR, GL_LINEAR, { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE }, GL_LEQUAL },
    { "s", SamplerFlat, 40, 24, 1, 1, StoreDepth, GpuDepths, 0, GL_LINEAR, GL_LINEAR, { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE }, GL_LEQUAL },
    { "g", SamplerCube, 16, 16, 1, 1, StoreDepth, GpuDepths, 0, GL_NEAREST, GL_NEAREST, { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE }, GL_GREATER },
    { "t", SamplerLayers, 40, 24, 3, 1, StoreDepth, GpuDepths, 0, GL_LINEAR, GL_LINEAR, { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE }, GL_LESS },
    { "y", SamplerLayers, 20, 12, 5, 5, StoreBytes, GpuBytes, 0, GL_LINEAR_MIPMAP_NEAREST, GL_LINEAR, { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_REPEAT }, GL_LEQUAL },
    { "z", SamplerDeep, 12, 10, 6, 1, StoreBytes, GpuBytes, 0, GL_LINEAR, GL_LINEAR, { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_MIRRORED_REPEAT }, GL_LEQUAL },
    { "h", SamplerFlat, 130, 70, 1, 1, StoreFloats, GpuHalves, 0, GL_LINEAR, GL_LINEAR, { GL_MIRRORED_REPEAT, GL_REPEAT, GL_REPEAT }, GL_LEQUAL },
    { "f", SamplerFlat, 90, 50, 1, 1, StoreFloats, GpuWords, 0, GL_NEAREST, GL_NEAREST, { GL_REPEAT, GL_REPEAT, GL_REPEAT }, GL_LEQUAL },
    { "n", SamplerFlat, 300, 250, 1, 9, StoreBytes, GpuBytes, 1, GL_NEAREST_MIPMAP_NEAREST, GL_NEAREST, { GL_REPEAT, GL_REPEAT, GL_REPEAT }, GL_LEQUAL },
    { "w", SamplerFlat, 17, 9, 1, 1, StoreWholes, GpuWords, 0, GL_NEAREST, GL_NEAREST, { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_REPEAT }, GL_LEQUAL },
    { "c", SamplerFlat, 37, 21, 1, 1, StoreBytes, GpuBytes, 0, GL_NEAREST, GL_NEAREST, { GL_REPEAT, GL_REPEAT, GL_REPEAT }, GL_LEQUAL },    // for whole shaders, which make much of what is a little off
    { "d", SamplerFlat, 33, 65, 1, 1, StoreDepth, GpuDepths, 0, GL_NEAREST, GL_NEAREST, { GL_REPEAT, GL_CLAMP_TO_EDGE, GL_REPEAT }, GL_LEQUAL },
};
#define SAMPLES (int)(sizeof samples / sizeof *samples)

static uint32_t randomBits(void) { static uint32_t state = 12345; state ^= state << 13; state ^= state >> 17; state ^= state << 5; return state; }

static void makeSamples(void) {
    for (int index = 0; index < 256; index++) glStraight[index] = index <= 10 ? (float)index / 255 / 12.92f : powf(((float)index / 255 + 0.055f) / 1.055f, 2.4f);
    for (int which = 0; which < SAMPLES; which++) {
        Sample *one = &samples[which];
        int faces = one->shape == SamplerCube ? 6 : 1, texelBytes = one->format == GpuWords ? 16 : one->format == GpuHalves ? 8 : 4, slices = one->shape == SamplerLayers ? one->depth : faces;
        GpuLayout layout = layoutTexture(one->width, one->height, one->shape == SamplerDeep ? one->depth : 1, slices, one->levels, texelBytes, 0);
        uint32_t place = take(layout.bytes, PAGE), state[6];
        one->texture.looking = (Looking){ .minimum = one->minimum, .magnified = one->magnified, .wrap = { one->wrap[0], one->wrap[1], one->wrap[2] }, .compares = 1, .compareFunction = one->compareFunction, .most = 1000, .leastLevel = -1000, .mostLevel = 1000 };
        for (int face = 0; face < faces; face++) for (int level = 0; level < one->levels; level++) {
            Plane *plane = &one->texture.levels[face][level];
            *plane = (Plane){ .width = one->width >> level ? one->width >> level : 1, .height = one->height >> level ? one->height >> level : 1, .depth = one->depth, .samples = 1, .store = one->store, .channels = 4, .isCurved = one->isCurved };
            size_t texels = (size_t)plane->width * (size_t)plane->height * (size_t)plane->depth, words = one->store == StoreFloats || one->store == StoreWholes ? 4 : 1;
            uint32_t *data = plane->data = malloc(texels * words * 4);
            for (size_t index = 0; index < texels * words; index++) {
                uint32_t bits = randomBits();
                Word word = { .u = bits };
                if (one->store == StoreBytes && which < 2) word.u = (bits & 0x1F1F1F1F) + 0x01010101u * (uint32_t)(level * 28);     // so that a level that is a little off does not matter much
                if (one->store == StoreDepth) word.f = (float)(bits & 0xFFFFF) / 0x100000;
                if (one->store == StoreFloats) word.f = one->format == GpuHalves ? halfToFloat(bits & 0x3FFF) : (float)(int32_t)bits / 1e8f;
                data[index] = word.u;
            }
            for (int slice = 0; slice < plane->depth; slice++) for (int y = 0; y < plane->height; y++) for (int x = 0; x < plane->width; x++) {
                const uint32_t *from = data + placeIn(plane, x, y, slice) * words;
                uint8_t *to = at(place + placeOfTexel(&layout, level, one->shape == SamplerCube ? face : slice, x, y));
                if (one->format == GpuHalves) for (int channel = 0; channel < 4; channel++) ((uint16_t *)to)[channel] = (uint16_t)floatToHalf(((const Word *)from)[channel].f);
                else memcpy(to, from, words * 4);
            }
        }
        describeTexture(&layout, place, one->format, one->isCurved, 0, one->levels - 1, state);
        one->state = putBytes(state, sizeof state, 32);
        describeSampler(&one->texture.looking, one->shape, state);
        one->sampler = putBytes(state, sizeof state, 32);
    }
}

static const Sample *sampleOf(const Shader *shader, uint32_t use) {
    for (const ShaderField *field = shader->uniforms; field; field = field->next) if (field->kind == KindSampler && field->slot == shader->textures[use].slot)
    {
        for (int which = 0; which < SAMPLES; which++) if (strcmp(samples[which].name, field->name) == 0) return &samples[which];
        for (int which = SAMPLES - 1; which >= 0; which--) if (samples[which].format != GpuWords && (samples[which].levels == 1 || field->shape == SamplerCube) && samples[which].shape == field->shape && (samples[which].store == StoreDepth) == field->isShadow) return &samples[which];
    }
    fprintf(stderr, "there is no such texture\n");
    exit(1);
}

// MARK: - A program with what it is given

typedef struct { GpuCode pixels, corners, sorting; Shader *pixelShader, *cornerShader; uint32_t uniforms[4000]; int links[64], cornerLinks[64], linkCount; } Program;

static uint32_t numbersFor(const GpuCode *code, const Shader *shader, const uint32_t *uniforms) {
    Word *same = calloc((size_t)shader->sameCount + 1, sizeof *same), (*registers)[LANES] = calloc((size_t)shader->registerCount, sizeof *registers);
    uint32_t place = take((uint32_t)(code->numberCount + 1) * 4, 16), *to = (uint32_t *)at(place);
    prepareShader(shader, (const Word *)uniforms, same, registers);
    static uint32_t aside;
    if (code->usesAside && !aside) aside = take(GPU_ASIDE_BYTES, PAGE);
    uint32_t uniformPlace = code->readsUniforms ? putBytes(uniforms, (uint32_t)shader->uniformWords * 4, 64) : 0;
    for (int index = 0; index < code->numberCount; index++) {
        const GpuNumber *number = &code->numbers[index];
        switch (number->kind) {
        case GpuConstant: to[index] = number->value; break;
        case GpuSame: to[index] = same[number->value].u; break;
        case GpuUniform: to[index] = uniforms[number->value]; break;
        case GpuSameInverse: to[index] = bitsOf(1 / same[number->value].f); break;
        case GpuScaleX: to[index] = bitsOf(WIDTH / 2 * 64.0f); break;
        case GpuScaleY: to[index] = bitsOf(HEIGHT / 2 * 64.0f); break;
        case GpuScaleZ: case GpuOffsetZ: to[index] = bitsOf(0.5f); break;
        case GpuTexture: to[index] = sampleOf(shader, number->value >> 4)->state | (number->value & 15); break;
        case GpuSampler: to[index] = sampleOf(shader, number->value >> 4)->sampler | (number->value & 15); break;
        case GpuUniformPlace: to[index] = uniformPlace + number->value * 4; break;
        case GpuAside: to[index] = aside; break;
        default: break;         // only those that calculate want these
        case GpuTextureSize: { const Sample *one = sampleOf(shader, number->value >> 4); to[index] = (uint32_t)((number->value & 7) == 0 ? one->width : (number->value & 7) == 1 ? one->height : one->depth); if (number->value & 8) to[index] = bitsOf((float)to[index]); break; }
        }
    }
    free(same);
    free(registers);
    return place;
}

static Shader *readOrStop(const char *text, int isPixels) {
    Shader *shader = readShader(text, isPixels, 1);
    if (shader->problem) { fprintf(stderr, "%s:\n%s\n", shader->problem, text); exit(1); }
    return shader;
}
static void stopIfBad(const GpuCode *code, const char *text) { if (code->problem) { fprintf(stderr, "not translated, %s:\n%s\n", code->problem, text); exit(1); } }

static int printsWords;
static void printWords(const GpuCode *code) { if (printsWords) for (int index = 0; index < code->wordCount; index++) printf("%016llx\n", (unsigned long long)code->words[index]); }

static const ShaderField *fieldAt(const ShaderField *field, int slot) { while (field && !(slot >= field->slot && slot < field->slot + field->rows * field->columns * field->count)) field = field->next; return field; }

static void prepareProgram(Program *program, const char *cornerText, const char *pixelText, int isFlat) {
    int inputs[8];
    uint8_t flat[64];
    enum GpuTarget target = GpuFloatTarget;
    program->pixelShader = readOrStop(pixelText, 1);
    program->cornerShader = readOrStop(cornerText, 0);
    for (int index = 0; index < 4000 && !program->uniforms[1]; index++) program->uniforms[index] = bitsOf((float)(index % 61) * 0.3f + 0.1f);
    for (int index = 0; index < program->pixelShader->inputWords; index++) if (program->pixelShader->inputRegisters[index] >= 0) {
        flat[program->linkCount] = (uint8_t)isFlat;
        const ShaderField *to = fieldAt(program->pixelShader->inputs, index), *from = program->cornerShader->outputs;
        while (from && strcmp(from->name, to->name) != 0) from = from->next;
        program->cornerLinks[program->linkCount] = from ? program->cornerShader->outputRegisters[from->slot + index - to->slot] : -1;
        program->links[program->linkCount++] = program->pixelShader->inputRegisters[index];
    }
    for (int index = 0; index < 8; index++) inputs[index] = -1;
    for (const ShaderField *field = program->cornerShader->inputs; field; field = field->next) for (int one = 0; one < 4; one++) inputs[(strcmp(field->name, "place") == 0 ? 0 : 4) + one] = program->cornerShader->inputRegisters[field->slot + one];
    program->pixels = translatePixels(program->pixelShader, program->links, flat, program->linkCount, &target, 1, 0);
    stopIfBad(&program->pixels, pixelText);
    program->corners = translateCorners(program->cornerShader, inputs, NULL, 8, program->cornerLinks, program->linkCount, 0, 0, NULL, 0);
    program->sorting = translateCorners(program->cornerShader, inputs, NULL, 8, NULL, 0, 0, 1, NULL, 0);
    stopIfBad(&program->corners, cornerText);
    stopIfBad(&program->sorting, cornerText);
    printWords(&program->pixels); printWords(&program->corners); printWords(&program->sorting);
}

// MARK: - A drawing

static uint32_t larger(uint32_t one, uint32_t other) { return one > other ? one : other; }

// `corners`: for each its place and four values. The picture has four floats for each pixel, the lowest row first.
static void addDrawing(Program *program, const float (*corners)[8], uint32_t cornerCount, int isFlat, uint32_t tiles, uint32_t states, uint32_t picture) {
    const GpuCode *codes[3] = { &program->pixels, &program->corners, &program->sorting };
    uint32_t places[3], numbers[3], values = putBytes(corners, cornerCount * 32, 16);
    for (int which = 0; which < 3; which++) {
        places[which] = putBytes(codes[which]->words, (uint32_t)codes[which]->wordCount * 8, 256);
        take(256, 8);       // it reads ahead
        numbers[which] = numbersFor(codes[which], which ? program->cornerShader : program->pixelShader, program->uniforms);
    }
    uint32_t record[16], sizes[2];
    for (int which = 0; which < 2; which++) sizes[which] = larger((uint32_t)(codes[1 + which]->inputWords + 7) / 8, (uint32_t)(codes[1 + which]->outputWords + 7) / 8);
    record[0] = 1u << 1 | 1u << 12 | 1u << 18 | (uint32_t)program->linkCount << 24 | (program->pixels.writesDepth ? 3u << 8 : 0);
    record[1] = sizes[1] | sizes[0] << 16;
    for (int which = 0; which < 3; which++) {
        record[2 + which * 2] = places[which] | (uint32_t)codes[which]->isFourWay | (codes[which]->isInParts ? 0 : 2);      // 2: it begins with its last part
        record[3 + which * 2] = numbers[which];
    }
    for (uint32_t which = 0; which < 2; which++) {
        record[8 + which * 4] = values + which * 16;
        record[9 + which * 4] = 0x4408;
        record[10 + which * 4] = 32;
        record[11 + which * 4] = 0xFFFFFF;
    }
    uint32_t recordPlace = putBytes(record, sizeof record, 32);

    Task *drawing = &job->drawings[job->count++];
    drawing->tiles = tiles; drawing->tilesBytes = TILES_BYTES; drawing->states = states;
    // Which triangle is in which tile, of 16 x 16.
    listEnd = drawing->sortStart = take(0, 64);
    begin(119, 2);
    begin(120, 9); bits(8, 3, 1); bits(11, 3, 1); bits(32, 16, WIDTH - 1); bits(48, 16, HEIGHT - 1);
    begin(19, 1);
    begin(92, 5);
    begin(6, 1);
    begin(107, 9); bits(32, 16, WIDTH); bits(48, 16, HEIGHT);
    begin(96, 4); bits(0, 2, 3); bits(12, 3, 7); bits(22, 2, 1);
    begin(104, 5); bits(0, 32, bitsOf(1));
    begin(105, 5); bits(0, 32, bitsOf(1));
    begin(110, 9); bits(0, 32, bitsOf(WIDTH / 2 * 64.0f)); bits(32, 32, bitsOf(HEIGHT / 2 * 64.0f));
    begin(111, 9); bits(0, 32, bitsOf(0.5f)); bits(32, 32, bitsOf(0.5f));
    begin(109, 9); bits(32, 32, bitsOf(1));
    begin(108, 9); bits(0, 22, WIDTH / 2 * 256); bits(32, 22, HEIGHT / 2 * 256);
    begin(83, 2);
    begin(87, 5);
    begin(86, 9);
    if (isFlat) { begin(98, 5); bits(8, 24, (1u << program->linkCount) - 1); bits(6, 2, 1); bits(4, 2, 1); } else begin(97, 1);
    begin(99, 1);
    begin(88, 1);
    begin(74, 2);
    begin(91, 5); bits(0, 4, 15); bits(16, 16, bitsOf(1) >> 16);
    begin(71, 2); bits(0, 8, 0x44);
    begin(64, 5); bits(0, 32, recordPlace | 2);
    begin(36, 10); bits(0, 8, 4); bits(8, 32, cornerCount);
    begin(4, 1);
    drawing->sortEnd = listEnd;

    listEnd = take(0, 64);
    uint32_t tileStart = listEnd;
    begin(125, 1);
    begin(26, 1);
    begin(56, 2); bits(0, 6, 2);
    begin(54, 5);
    begin(21, 2);
    begin(29, 13); bits(12, 6, 9); bits(28, 20, WIDTH * 16); bits(64, 32, picture);
    begin(25, 1);
    begin(27, 1);
    begin(18, 1);
    uint32_t tileEnd = listEnd;
    listEnd = drawing->listStart = take(0, 64);
    begin(121, 9); bits(8, 16, WIDTH); bits(24, 16, HEIGHT); bits(46, 1, 1); bits(52, 3, 1); bits(55, 3, 1);
    begin(121, 9); bits(0, 3, 2); bits(18, 7, 16 * 4 / 2 - 1); bits(25, 2, 2); bits(27, 5, 10); bits(32, 32, bitsOf(-7));    // cleared to -7, 0, 0, 0
    begin(121, 9); bits(0, 3, 3);       // the rest of that color, or what was last drawn left one here
    begin(121, 9); bits(0, 3, 4);
    begin(121, 9); bits(0, 4, 1); bits(16, 32, bitsOf(1));
    begin(126, 2); bits(2, 1, 1);
    begin(123, 5); bits(0, 32, tiles);
    begin(122, 9); bits(16, 8, 1); bits(24, 8, 1); bits(32, 12, 1); bits(44, 12, 1);
    for (int turn = 0; turn < 2; turn++) {
        begin(124, 4);
        begin(26, 1);
        begin(29, 13); bits(0, 4, 8);
        if (!turn) begin(25, 1);
        begin(27, 1);
    }
    begin(19, 1);
    begin(20, 9); bits(0, 32, tileStart); bits(32, 32, tileEnd);
    begin(23, 3);
    begin(13, 1);
    drawing->listEnd = listEnd;
}

// MARK: - What is tried

typedef struct { const char *body; float allowed; int isOnlyPixels; const char *path; } Trial;     // allowed: the difference, as a share of numbers above 1
#define USUAL 3e-5f
#define ROUGH 3e-4f                     // for the hardware's functions, one after another
static const Trial usualTrials[] = {
    { "void main() { o = v; }", 0, 0 },
    { "void main() { o = vec4(v.x + v.y, v.x - v.y, v.x * v.y, v.x / (v.y * v.y + 0.5)); }", USUAL, 0 },
    { "void main() { o = vec4(abs(v.x), sign(v.y), floor(v.z * 3.0), ceil(v.w * 3.0)); }", USUAL, 0 },
    { "void main() { o = vec4(trunc(v.x * 5.0), round(v.y * 5.0 + 0.1), fract(v.z), mod(v.w, 0.7)); }", USUAL, 0 },
    { "void main() { o = vec4(min(v.x, v.y), max(v.z, v.w), clamp(v.x, -0.2, 0.4), mix(v.x, v.y, 0.3)); }", USUAL, 0 },
    { "void main() { o = vec4(sqrt(abs(v.x)), inversesqrt(abs(v.y) + 0.1), length(v.xyz), normalize(v.xyz + 2.0).x); }", USUAL, 0 },
    { "void main() { o = vec4(sin(v.x * 6.0), cos(v.y * 6.0), tan(v.z), atan(v.x, v.y)); }", ROUGH, 0 },
    { "void main() { o = vec4(asin(v.x * 0.5), acos(v.y * 0.5), atan(v.z), pow(abs(v.x) + 0.1, 2.3)); }", ROUGH, 0 },
    { "void main() { o = vec4(sinh(v.x), cosh(v.y), tanh(v.z), asinh(v.w)); }", ROUGH, 0 },
    { "void main() { o = vec4(acosh(abs(v.x) + 1.2), atanh(v.y * 0.4), exp(v.z), log(abs(v.w) + 0.1)); }", ROUGH, 0 },
    { "void main() { o = vec4(exp2(v.x), log2(abs(v.y) + 0.1), smoothstep(-1.0, 1.0, v.z), step(0.1, v.w)); }", ROUGH, 0 },
    { "void main() { int a = int(v.x * 50.0), b = int(v.y * 9.0); o = vec4(float(a + b), float(a * b), float(b == 0 ? 0 : a / b), float(b == 0 ? 0 : a % b)); }", 0, 0 },
    { "void main() { uint a = uint(v.x * 50.0 + 90.0), b = uint(v.y * 3.0 + 5.0); o = vec4(float(a / b), float(a % b), float(a << 3u), float(a >> b)); }", 0, 0 },
    { "void main() { uint a = floatBitsToUint(v.x * 7.0), b = floatBitsToUint(v.y) >> uint(v.z * 9.0 + 12.0); o = uintBitsToFloat(uvec4(a / b >> 9u, a % b >> 9u, uint(int(a) / int(b)) & 0x7FFFFFu, uint(int(a) % int(b)) & 0x7FFFFFu) | 0x3F800000u); }", 0, 0 },
    { "void main() { uint a = floatBitsToUint(v.x) * floatBitsToUint(v.y); o = vec4(float(a & 65535u), float(a >> 16u), 0.0, 1.0); }", 0, 0 },
    { "void main() { int a = int(v.x * 99.0), b = int(v.y * 99.0); o = vec4(float(a & b), float(a | b), float(a ^ b), float(~a >> 2)); }", 0, 0 },
    { "void main() { int a = int(v.x * 9.0); o = vec4(float(min(a, 2)), float(max(a, -3)), float(abs(a)), float(sign(a))); }", 0, 0 },
    { "void main() { int a = int(v.x * 5.0), b = int(v.y * 5.0); uint c = uint(a + 9), d = uint(b + 9); o = vec4(a < b ? 1.0 : 2.0, a <= b ? 1.0 : 2.0, c < d ? 1.0 : 2.0, c <= d ? 1.0 : 2.0) + vec4(a == b ? 4.0 : 0.0, a != b ? 4.0 : 0.0, -a > b ? 4.0 : 0.0, c >= d ? 4.0 : 0.0); }", 0, 0 },
    { "void main() { uint a = floatBitsToUint(v.x); vec2 p = unpackHalf2x16(packHalf2x16(v.yz)); o = vec4(uintBitsToFloat(a), p, isnan(v.w) || isinf(v.w) ? 1.0 : 0.0); }", USUAL, 0 },
    { "void main() { float n = v.x > 0.0 ? 1.0 / 0.0 : (v.y - v.y) / 0.0; o = vec4(isinf(n) ? 1.0 : 0.0, isnan(n) ? 1.0 : 0.0, v.x <= v.y ? 1.0 : 0.0, v.x == v.y ? 1.0 : v.x != v.z ? 2.0 : 3.0); }", 0, 0 },
    { "void main() { o = vec4(dFdx(v.x), dFdy(v.y), fwidth(v.z), v.x < v.y && v.z >= v.w ? 1.0 : 2.0); }", USUAL, 1 },
    { "void main() { o = vec4(list[int(v.x * 4.0 + 5.0) % 5], list[4], 0.0, 1.0); }", 0, 0 },
    { "void main() { float sum = 0.0; for (int i = 0; i < 100; i++) { if (i % 7 == 3) continue; if (float(i) > v.x * 20.0 + 25.0) break; sum += v.y; } o = vec4(sum); }", ROUGH, 0 },
    { "void main() { float x = abs(v.x) + 0.01; int turns = 0; while (x < 4.0) { x *= 1.5; turns++; } do { turns += 10; } while (turns < 20); o = vec4(float(turns), x, 0.0, 1.0); }", USUAL, 0 },
    { "void main() { vec4 c = v; if (v.x > 0.0) { c = c.wzyx * 2.0; if (v.y > 0.5) c += 1.0; } else c.xy = sin(c.zw); o = c; }", ROUGH, 0 },
    { "void main() { mat4 m = mat4(list[0], v.x, list[1], 0.0, v.y, list[2], 1.0, 0.5, 0.0, v.z, list[3], v.w, 1.0, 2.0, 3.0, list[4]); o = m * (m * (m * v)) * 0.1; }", ROUGH, 0 },
    { "void main() { vec4 s = vec4(0.0); for (int i = 0; i < 9; i++) for (int k = 0; k < i; k++) s += float(i * k) * v.wxyz * 0.01; o = s; }", ROUGH, 0 },
    { "float n(vec2 p) { return fract(sin(dot(p, vec2(12.9898, 78.233)) * 0.1) * 43.5453); } void main() { vec2 p = v.xy * 3.0, i = floor(p), f = fract(p); f = f * f * (3.0 - 2.0 * f); o = vec4(mix(mix(n(i), n(i + vec2(1, 0)), f.x), mix(n(i + vec2(0, 1)), n(i + 1.0), f.x), f.y), f, 1.0); }", 2e-3f, 0 },
    { "void main() { o = vec4(gl_FragCoord.xy, gl_FragCoord.z, gl_FragCoord.w); }", 1e-4f, 2 },
    { "void main() { if (v.x < 0.0) discard; o = vec4(v.y, 1.0, 2.0, 3.0); }", 0, 3 },
    // Textures. Between texels the hardware goes in 256 steps.
    #define STEPS 8e-3f
    #define LEVEL 6e-2f                 // it may be half a level off, as OpenGL allows
    #define CURVED 4e-4f                // what the hardware makes of an sRGB byte
    { "uniform sampler2D a; void main() { o = textureLod(a, v.xy, 0.0); }", STEPS, 0 },
    { "uniform sampler2D a; void main() { o = textureLod(a, v.xy, v.z * 2.0); }", STEPS, 0 },
    { "uniform sampler2D a; void main() { o = texture(a, v.xy * 0.2); }", LEVEL, 1 },
    { "uniform sampler2D a; void main() { o = texture(a, v.xy * 0.1, 1.5); }", LEVEL, 1 },
    { "uniform sampler2D a; void main() { o = textureGrad(a, v.xy, v.zw * 0.1, v.yx * 0.1); }", LEVEL, 0 },
    { "uniform sampler2D a; void main() { o = textureLodOffset(a, v.xy, 0.0, ivec2(3, -2)); }", STEPS, 0 },
    { "uniform sampler2D n; void main() { o = textureLod(n, v.xy, 0.0); }", CURVED, 0 },
    { "uniform sampler2D n; void main() { ivec2 p = ivec2(v.xy * 60.0) + 75; int l = int(v.z) & 1; o = texelFetch(n, p >> l, l); }", CURVED, 0 },
    { "uniform sampler2D n; void main() { ivec2 p = ivec2(v.xy * 7.0) + 9; o = texelFetchOffset(n, p, 3, ivec2(1, 2)); }", CURVED, 0 },
    { "uniform sampler2D h; void main() { o = textureLod(h, v.xy, 0.0); }", STEPS * 2, 0 },
    { "uniform highp sampler2D f; void main() { o = texelFetch(f, ivec2(v.xy * 12.0) + 14, 0) + textureLod(f, v.zw, 0.0); }", 0, 0 },
    { "uniform highp isampler2D w; void main() { ivec4 p = textureLod(w, v.xy, 0.0); o = vec4(p >> 9); }", 0, 0 },
    { "uniform highp sampler2D d; void main() { o = textureLod(d, v.xy, 0.0); }", 0, 0 },
    { "uniform samplerCube b; void main() { o = textureLod(b, v.xyz, 0.0); }", STEPS, 0 },
    { "uniform samplerCube b; void main() { o = textureLod(b, v.wzy, v.x * 2.0); }", STEPS, 0 },
    { "uniform samplerCube b; void main() { o = texture(b, vec3(v.xy * 0.2, 1.0)); }", LEVEL, 1 },
    { "uniform highp sampler2DShadow s; void main() { o = vec4(texture(s, v.xyz * 0.6), textureLod(s, v.yxw * 0.6, 0.0), 0.0, 1.0); }", STEPS, 0 },
    { "uniform highp samplerCubeShadow g; void main() { o = vec4(texture(g, vec4(v.xyz, v.w * 0.5 + 0.3))); }", 0, 1 },
    { "uniform highp sampler2DArrayShadow t; void main() { o = vec4(texture(t, vec4(v.xy, v.z + 1.0, 0.5))); }", STEPS, 1 },
    { "uniform highp sampler2DArray y; void main() { o = textureLod(y, vec3(v.xy, v.z * 2.0 + 1.0), 1.0) + texelFetch(y, ivec3(3, 4, int(v.w + 2.0)), 0); }", STEPS * 2, 0 },
    { "uniform highp sampler3D z; void main() { o = textureLod(z, v.xyz, 0.0); }", STEPS, 0 },
    { "uniform sampler2D a; uniform highp sampler3D z; void main() { o = vec4(textureSize(a, 0), textureSize(a, 2)) + vec4(textureSize(z, 0), 0.0); }", 0, 0 },
    { "uniform sampler2D a; void main() { vec4 c = vec4(0.0); for (int i = 0; i < 6; i++) { if (float(i) > v.x * 3.0 + 3.0) break; c += textureLod(a, v.xy + c.zw * 0.1 + float(i) * 0.13, float(i) * 0.5); } if (v.y > 0.3) c.x = textureLod(a, c.xy, 0.0).y; o = c; }", 0.1f, 0 },
    { "uniform sampler2D a; uniform sampler2D n; void main() { if (texelFetch(n, ivec2(v.xy * 9.0) + 11, 0).x < 0.2) discard; o = textureLod(a, v.zw, 0.0) * 2.0; }", STEPS * 2, 3 },
};
static const Trial *trials = usualTrials;
static int trialCount = (int)(sizeof usualTrials / sizeof *usualTrials);

static char *readFile(const char *path) {
    FILE *file = fopen(path, "r");
    char *text = calloc(1, 1 << 20);
    if (!file || !text || !fread(text, 1, (1 << 20) - 1, file)) { perror(path); exit(1); }
    fclose(file);
    return text;
}

// What goes to a whole shader's pixels: each number is one of the four of `v`, stronger or weaker.
static float strengthOf(int slot) { return 0.25f + 0.05f * (float)slot; }
static void makeCorners(const char *pixels, char *to, size_t room) {
    Shader *shader = readOrStop(pixels, 1);
    char work[8000] = "";
    size_t length = (size_t)snprintf(to, room, "#version 300 es\nprecision highp float; in vec4 place; in vec4 value;"), done = 0;
    for (const ShaderField *field = shader->inputs; field; field = field->next) {
        length += (size_t)snprintf(to + length, room - length, " out %s%.0d %s[%d];", field->columns > 1 ? "mat" : field->rows > 1 ? "vec" : "float", field->columns > 1 ? field->columns : field->rows > 1 ? field->rows : 0, field->name, field->count);
        if (!field->isArray) length -= 1 + (size_t)snprintf(NULL, 0, "[%d]", field->count), length += (size_t)snprintf(to + length, room - length, ";");
        for (int one = 0, size = field->rows * field->columns; one < size * field->count; one++) {
            done += (size_t)snprintf(work + done, sizeof work - done, " %s", field->name);
            if (field->isArray) done += (size_t)snprintf(work + done, sizeof work - done, "[%d]", one / size);
            if (field->columns > 1) done += (size_t)snprintf(work + done, sizeof work - done, "[%d]", one % size / field->rows);
            if (field->rows > 1) done += (size_t)snprintf(work + done, sizeof work - done, "[%d]", one % size % field->rows);
            done += (size_t)snprintf(work + done, sizeof work - done, " = value[%d] * %f;", (field->slot + one) % 4, (double)strengthOf(field->slot + one));
        }
    }
    snprintf(to + length, room - length, " void main() { gl_Position = place;%s }", work);
    freeShader(shader);
}

static void readTrials(const char *path) {
    static Trial read[LIMIT / 2];
    static char lines[LIMIT / 2][16000];
    FILE *file = fopen(path, "r");
    if (!file) { perror(path); exit(1); }
    read[0] = usualTrials[0];           // by which the others are measured
    for (trialCount = 1; trialCount < LIMIT / 2 && fgets(lines[trialCount], sizeof lines[0], file); trialCount++) {
        lines[trialCount][strcspn(lines[trialCount], "\n")] = 0;
        const char *line = lines[trialCount];
        read[trialCount] = *line == '@' ? (Trial){ readFile(line + 1), STEPS, 1, line + 1 } : (Trial){ line, 1e-3f, strstr(line, "dFd") != NULL, NULL };
    }
    fclose(file);
    trials = read;
}

// The lane of ShaderRun.c that is the pixel: they are in squares of four.
static int laneOf(int x, int y) { return ((y >> 1) * 8 + (x >> 1)) * 4 + (y & 1) * 2 + (x & 1); }

typedef struct { const Trial *trial; int isCorner; Program program; } Drawn;
static Drawn drawn[LIMIT];
static float cornerValues[LANES][4];    // what the corners of each lane are given

static void makeAll(void) {
    static const char pixelHead[] = "#version 300 es\nprecision highp float; precision highp int; in vec4 v; uniform float list[5]; out vec4 o;\n";
    static const char cornerHead[] = "#version 300 es\nprecision highp int; in vec4 place; in vec4 v; uniform float list[5]; flat out vec4 o;\n";
    // One triangle over everything, seen at a slant, so that nothing in it is even.
    static const float whole[3][8] = { { -1, -1, 0, 1, -1.13f, 1.61f, -0.72f, 1.07f }, { 3 * 1.5f, -1.5f, 0.2f, 1.5f, 3.33f, -0.41f, 1.92f, -2.6f }, { -0.8f, 3 * 0.8f, 0.1f, 0.8f, 0.52f, -2.32f, 0.94f, 1.7f } };
    static float small[LANES * 3][8];
    for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) {
        int lane = laneOf(x, y);
        for (int one = 0; one < 4; one++) cornerValues[lane][one] = (float)((lane * 7 + one * 5) % 64) / 23 - 1.0937f;       // not at the edge of any texel
        static const float around[3][2] = { { -0.4f, -0.4f }, { 0.45f, -0.35f }, { 0, 0.45f } };
        for (int corner = 0; corner < 3; corner++) {
            float *to = small[lane * 3 + corner];
            to[0] = ((float)x + 0.5f + around[corner][0]) / (WIDTH / 2) - 1; to[1] = ((float)y + 0.5f + around[corner][1]) / (HEIGHT / 2) - 1; to[2] = 0; to[3] = 1;
            memcpy(to + 4, cornerValues[lane], 16);
        }
    }
    job->mark = 0x4A555047;
    uint32_t tiles = take(TILES_BYTES, PAGE), states = take(STATES_BYTES, PAGE);
    int count = 0;
    for (int isCorner = 0; isCorner < 2; isCorner++) for (int index = 0; index < trialCount; index++) if (!isCorner || !trials[index].isOnlyPixels) drawn[count++] = (Drawn){ .trial = &trials[index], .isCorner = isCorner };
    makeSamples();
    job->resultBytes = (uint32_t)count * PICTURE_BYTES;
    job->results = take(job->resultBytes, PAGE);
    for (int index = 0; index < count; index++) {
        Drawn *one = &drawn[index];
        char pixels[20000], corners[20000];
        if (one->trial->path) {
            for (int word = 0; word < 4000; word++) one->program.uniforms[word] = bitsOf((float)((word * 37 + index) % 61) * 0.011f + 0.02f);      // so little light that it is not all white
            makeCorners(one->trial->body, corners, sizeof corners);
            prepareProgram(&one->program, corners, one->trial->body, 0);
        } else if (one->isCorner) {
            const char *body = strstr(one->trial->body, "void main()");
            snprintf(corners, sizeof corners, "%s%.*svoid work()%s void main() { gl_Position = place; work(); }", cornerHead, (int)(body - one->trial->body), one->trial->body, body + 11);
            snprintf(pixels, sizeof pixels, "#version 300 es\nprecision highp float; flat in vec4 o; out vec4 c; void main() { c = o; }");
        } else {
            snprintf(corners, sizeof corners, "#version 300 es\nin vec4 place; in vec4 value; out vec4 v; void main() { gl_Position = place; v = value; }");
            snprintf(pixels, sizeof pixels, "%s%s", pixelHead, one->trial->body);
        }
        if (!one->trial->path) prepareProgram(&one->program, corners, pixels, one->isCorner);
        if (one->isCorner) addDrawing(&one->program, (const float (*)[8])small, LANES * 3, 1, tiles, states, job->results + (uint32_t)index * PICTURE_BYTES);
        else addDrawing(&one->program, whole, 3, 0, tiles, states, job->results + (uint32_t)index * PICTURE_BYTES);
    }
}

// MARK: - The comparison

static void placeOfPixel(int x, int y, float place[4]) { // of the large triangle
    float across = ((float)x + 0.5f) / 32, up = ((float)y + 0.5f) / 8;
    place[0] = (float)x + 0.5f; place[1] = (float)y + 0.5f;
    place[2] = 0.5f + 0.5f * (across * 0.2f / 1.5f + up * 0.1f / 0.8f);
    place[3] = 1 + across * (1 / 1.5f - 1) + up * (1 / 0.8f - 1);
}

// What ShaderRun.c makes of the same values.
static void runHere(const Drawn *one, const float values[LANES][4], float results[LANES][4], uint32_t gone[LANES]) {
    const Shader *shader = one->isCorner ? one->program.cornerShader : one->program.pixelShader;
    Word *same = calloc((size_t)shader->sameCount + 1, sizeof *same), (*registers)[LANES] = calloc((size_t)shader->registerCount, sizeof *registers);
    prepareShader(shader, (const Word *)one->program.uniforms, same, registers);
    for (int lane = 0; lane < LANES; lane++) {
        if (one->isCorner) { for (const ShaderField *field = shader->inputs; field; field = field->next) if (strcmp(field->name, "v") == 0) for (int part = 0; part < 4; part++) if (shader->inputRegisters[field->slot + part] >= 0) registers[shader->inputRegisters[field->slot + part]][lane].f = values[lane][part]; }
        else for (int part = 0; part < shader->inputWords; part++) if (shader->inputRegisters[part] >= 0) registers[shader->inputRegisters[part]][lane].f = values[lane][part % 4] * (one->trial->path ? strengthOf(part) : 1);
    }
    for (int y = 0; y < HEIGHT && one->trial->path; y++) for (int x = 0; x < WIDTH; x++) {
        float place[4];
        placeOfPixel(x, y, place);
        for (int part = 0; part < 4; part++) if (shader->fragPlace[part] >= 0) registers[shader->fragPlace[part]][laneOf(x, y)].f = place[part];
        if (shader->isFront >= 0) registers[shader->isFront][laneOf(x, y)].u = ~0u;
    }
    Bound bound[200];
    for (int index = 0; index < shader->textureCount && index < 200; index++) {
        const Sample *sample = sampleOf(shader, (uint32_t)index);
        bound[index] = (Bound){ .texture = &sample->texture, .looking = &sample->texture.looking, .last = sample->minimum >= GL_NEAREST_MIPMAP_NEAREST ? sample->levels - 1 : 0, .isReady = 1 };
    }
    runShader(shader, (const Word *)one->program.uniforms, registers, lookIntoTexture, bound);
    for (int lane = 0; lane < LANES; lane++) {
        for (int part = 0; part < 4; part++) results[lane][part] = shader->outputRegisters[part] >= 0 ? registers[shader->outputRegisters[part]][lane].f : 0;
        gone[lane] = shader->discarded >= 0 ? registers[shader->discarded][lane].u : 0;
    }
    free(same);
    free(registers);
}

static int checkResults(const char *path) {
    static uint8_t head[PAGE];
    static float made[LIMIT + 1][LANES][4], values[LANES][4];
    const Job *said = (const Job *)head;
    FILE *file = fopen(path, "rb");
    int bad = 0;
    uint32_t count = job->count;
    if (!file || fread(head, 1, PAGE, file) != PAGE || said->mark != job->mark) { fprintf(stderr, "there are no results\n"); return 1; }
    for (uint32_t index = 0; index < count; index++) for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) if (fread(made[index][laneOf(x, y)], 16, 1, file) != 1) { fprintf(stderr, "results are missing\n"); return 1; }
    fclose(file);
    if (said->errors) { printf("%u errors of the bus\n", said->errors); bad++; }
    memcpy(values, made[0], sizeof values);     // what goes over from the corners, as the GPU has it: from the first drawing
    uint32_t instructions = 0;
    for (uint32_t index = 0; index < count; index++) {
        const Drawn *one = &drawn[index];
        const GpuCode *code = one->isCorner ? &one->program.corners : &one->program.pixels;
        float wanted[LANES][4], most = 0;
        uint32_t gone[LANES];
        int wrong = 0, lane = 0, part = 0, different = 0;
        runHere(one, one->isCorner ? (const float (*)[4])cornerValues : (const float (*)[4])values, wanted, gone);
        for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) {
            int here = laneOf(x, y);
            if (one->trial->isOnlyPixels == 2) placeOfPixel(x, y, wanted[here]);
            if (one->trial == &trials[0] && !one->isCorner) { // the same for what goes over
                static const float corner[3][4] = { { -1.13f, 1.61f, -0.72f, 1.07f }, { 3.33f, -0.41f, 1.92f, -2.6f }, { 0.52f, -2.32f, 0.94f, 1.7f } };
                double b = ((double)x + 0.5) / 32, c = ((double)y + 0.5) / 8, a = 1 - b - c, w = 1 / (a + b / 1.5 + c / 0.8);
                for (int one4 = 0; one4 < 4; one4++) wanted[here][one4] = (float)((a * corner[0][one4] + b * corner[1][one4] / 1.5 + c * corner[2][one4] / 0.8) * w);
            }
            if (gone[here]) { wanted[here][0] = -7; wanted[here][1] = wanted[here][2] = wanted[here][3] = 0; }
            for (int which = 0; which < 4; which++) {
                float left = wanted[here][which], right = made[index][here][which], by = fabsf(left - right) / (fabsf(left) > 1 ? fabsf(left) : 1);
                if (isnan(left) && isnan(right)) continue;
                if (left == right) continue;
                float allowed = one->trial == &trials[0] && !one->isCorner ? 1e-5f : one->trial->allowed;
                if (!(by <= allowed)) { if (!wrong++) { lane = here; part = which; } }
                if (by > most || isnan(by)) most = by;
            }
        }
        for (int here = 0; here < LANES * 4; here++) { int before = 0; while (before < here && wanted[before / 4][before % 4] != wanted[here / 4][here % 4]) before++; different += before == here && !isnan(wanted[here / 4][here % 4]); }
        instructions += (uint32_t)code->wordCount;
        int isDone = said->drawings[index].status == 1;
        printf("%s %-7s %4d words %2d registers %6u us  by %.1e, %3d values  %.100s\n", !isDone ? "NOT DRAWN" : wrong ? "WRONG" : "right", one->isCorner ? "corners" : "pixels", code->wordCount, code->registerCount, said->drawings[index].microseconds, (double)most, different, one->trial->path ? one->trial->path : one->trial->body);
        if (wrong && isDone) printf("      %d wrong; lane %d, part %d: %.9g, not %.9g; given %.9g %.9g %.9g %.9g\n", wrong, lane, part, (double)made[index][lane][part], (double)wanted[lane][part],
                                    (double)(one->isCorner ? cornerValues : values)[lane][0], (double)(one->isCorner ? cornerValues : values)[lane][1], (double)(one->isCorner ? cornerValues : values)[lane][2], (double)(one->isCorner ? cornerValues : values)[lane][3]);
        if (wrong || !isDone) bad++;
    }
    printf("%u drawings, %d not right, %u instructions\n", count, bad, instructions);
    return bad != 0;
}

static int tryTranslation(const char *corners, const char *pixels) {
    int bad = 0;
    for (int isPixels = 0; isPixels < 2; isPixels++) {
        Shader *shader = readShader(readFile(isPixels ? pixels : corners), isPixels, 1);
        if (shader->problem) { printf("%s: %s\n", isPixels ? "pixels" : "corners", shader->problem); bad = 1; continue; }
        int *registers = calloc((size_t)(shader->inputWords + shader->outputWords + 1), sizeof *registers), linkCount = 0;
        uint8_t *flat = calloc((size_t)shader->inputWords + 1, 1);
        enum GpuTarget target = GpuHalfTarget;
        GpuCode code;
        if (isPixels) {
            for (int index = 0; index < shader->inputWords; index++) if (shader->inputRegisters[index] >= 0) registers[linkCount++] = shader->inputRegisters[index];
            code = translatePixels(shader, registers, flat, linkCount, &target, 1, 0);
        } else code = translateCorners(shader, shader->inputRegisters, NULL, shader->inputWords, shader->outputRegisters, shader->outputWords, 0, 0, NULL, 0);
        printf("%-7s %5d steps, %d textures: %s, %d instructions, %d numbers, %d registers\n", isPixels ? "pixels" : "corners", shader->stepCount, shader->textureCount, code.problem ? code.problem : "translated", code.wordCount, code.numberCount, code.registerCount);
        bad |= code.problem != NULL;
        freeGpuCode(&code);
        freeShader(shader);
        free(registers);
        free(flat);
    }
    return bad;
}

int main(int count, char **arguments) {
    if (count == 4 && strcmp(arguments[1], "translate") == 0) return tryTranslation(arguments[2], arguments[3]);
    printsWords = count >= 2 && strcmp(arguments[1], "words") == 0;
    if (count == 4 - printsWords) readTrials(arguments[--count]);
    if (!printsWords && count != 3) { fprintf(stderr, "usage: gpushaders make FILE | check FILE | words\n"); return 2; }
    makeAll();
    if (printsWords) return 0;
    if (strcmp(arguments[1], "check") == 0) return checkResults(arguments[2]);
    FILE *file = fopen(arguments[2], "wb");
    if (!file || fwrite(arena, 1, used, file) != used || fclose(file)) { perror(arguments[2]); return 1; }
    printf("%u drawings, %u bytes\n", job->count, used);
    return 0;
}
