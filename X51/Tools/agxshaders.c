// Whether the programs AgxCode.c writes for the M1's graphics chip give what ShaderRun.c gives on a processor: the
// trials are those of Tools/gpushaders.c, which also compares. Runs on the Mac.
//   agxshaders words          the instructions, one program to a line, for Mesa's disassembler
//   agxshaders make FILE      two pieces of memory for the chip, and where the commands of each drawing are
//   agxshaders check FILE     compares what the chip put into the second
// With a file of shaders after that, one to a line, those are tried instead.
#define main gpushadersMain
#include "gpushaders.c"
#undef main
#include "AgxList.h"
#include "AgxTexture.h"

#define PROGRAMS 0x1120000000ull
#define DATA 0x2000000000ull
#define PIECE (16u << 20)
typedef struct { uint32_t mark, count, programBytes, dataBytes, resultBytes, resultPlace; uint64_t commands[LIMIT]; } AgxJob;     // commands 0: not drawn

static AgxCode codeOf(const Drawn *one, int isPixels, AgxAttribute attributes[2]) {
    const Program *program = &one->program;
    static uint8_t isFlat[64];
    memset(isFlat, one->isCorner, sizeof isFlat);
    if (isPixels) return agxPixels(program->pixelShader, program->links, isFlat, program->linkCount, &(AgxTarget){ .isThere = 1, .isMemory = 1, .mask = 15, .format = AgxWords }, 1, (AgxSamples){ .count = 1 });
    for (int which = 0; which < 2; which++) {
        attributes[which] = (AgxAttribute){ { -1, -1, -1, -1 }, GL_FLOAT, 4, 0, 0, 32, 0 };
        for (const ShaderField *field = program->cornerShader->inputs; field; field = field->next) if ((strcmp(field->name, "place") == 0) != which) for (int channel = 0; channel < 4; channel++) attributes[which].registers[channel] = program->cornerShader->inputRegisters[field->slot + channel];
    }
    return agxCorners(program->cornerShader, attributes, 2, program->cornerLinks, program->linkCount, 0);
}

static AgxPiece programs = { NULL, PROGRAMS, 0, PIECE }, data = { NULL, DATA, 0, PIECE };
static uint64_t putData(const void *from, uint32_t count) { uint64_t seen; void *to = takeAgx(&data, count, 64, &seen); if (!to) { fprintf(stderr, "too much\n"); exit(1); } memcpy(to, from, count); return seen; }

// The textures of gpushaders.c, as this chip wants them.
static struct { uint64_t state[3], sampler; } described[SAMPLES];
static void placeSamples(void) {
    for (int which = 0; which < SAMPLES; which++) {
        const Sample *one = &samples[which];
        int slices = one->shape == SamplerCube ? 6 : one->depth, texelBytes = one->format == GpuWords ? 16 : one->format == GpuHalves ? 8 : 4;
        AgxLayout layout = layoutAgxTexture(one->width, one->height, slices, one->levels, texelBytes);
        uint64_t seen;
        uint8_t *to = takeAgx(&data, layout.bytes, 0x4000, &seen);
        if (!to) { fprintf(stderr, "too much\n"); exit(1); }
        for (int slice = 0; slice < slices; slice++) for (int level = 0; level < one->levels; level++) {
            const Plane *plane = &one->texture.levels[one->shape == SamplerCube ? slice : 0][level];
            size_t words = one->store == StoreFloats || one->store == StoreWholes ? 4 : 1;
            for (int y = 0; y < plane->height; y++) for (int x = 0; x < plane->width; x++) {
                const uint32_t *from = (const uint32_t *)plane->data + placeIn(plane, x, y, one->shape == SamplerCube ? 0 : slice) * words;
                uint8_t *texel = to + placeOfAgxTexel(&layout, level, slice, x, y);
                if (one->format == GpuHalves) for (int channel = 0; channel < 4; channel++) ((uint16_t *)texel)[channel] = (uint16_t)floatToHalf(((const Word *)from)[channel].f);
                else memcpy(texel, from, words * 4);
            }
        }
        describeAgxTexture(&layout, seen, one->format, one->shape, one->store == StoreWholes ? HolderWhole : HolderFloat, one->isCurved, 0, one->minimum >= GL_NEAREST_MIPMAP_NEAREST ? one->levels - 1 : 0, described[which].state);
        Looking looking = one->texture.looking;
        looking.compares = one->store == StoreDepth && strcmp(one->name, "d") != 0;
        described[which].sampler = describeAgxSampler(&looking, one->shape);
    }
}

static void prepare(AgxProgram *program, const AgxCode *code, const Shader *shader, const uint32_t *uniforms, uint64_t results, uint64_t corners) {
    uint64_t seen;
    Word *same = calloc((size_t)shader->sameCount + 1, sizeof *same), (*registers)[LANES] = calloc((size_t)shader->registerCount, sizeof *registers);
    prepareShader(shader, (const Word *)uniforms, same, registers);
    uint32_t *numbers = takeAgx(&data, (uint32_t)(code->firstNumber + code->numberCount) * 4, 64, &seen);
    uint64_t *addresses = (uint64_t *)numbers;
    addresses[AgxNumbersPlace] = seen + (uint32_t)code->firstNumber * 4;
    addresses[AgxUniformsPlace] = putData(uniforms, 256);
    addresses[AgxMemoryPlace] = results;
    if (corners) { addresses[AgxAttributePlaces] = corners; addresses[AgxAttributePlaces + 1] = corners + 16; }
    for (int index = 0; index < code->numberCount; index++) {
        const GpuNumber *number = &code->numbers[index];
        uint32_t *to = &numbers[code->firstNumber + index];
        switch ((int)number->kind) {
        case GpuConstant: *to = number->value; break;
        case GpuSame: *to = same[number->value].u; break;
        case GpuScaleZ: case GpuOffsetZ: *to = bitsOf(0.5f); break;
        case AgxMemoryRow: *to = WIDTH; break;
        case AgxLastCorner: *to = LANES * 3 - 1; break;
        case GpuTextureSize: { const Sample *one = sampleOf(shader, number->value >> 4); *to = (uint32_t)((number->value & 7) == 0 ? one->width : (number->value & 7) == 1 ? one->height : one->depth); break; }
        default: *to = 0; break;
        }
    }
    free(same); free(registers);
    uint8_t *to = takeAgx(&programs, (uint32_t)code->byteCount, 128, &program->place);
    if (!to) { fprintf(stderr, "too much\n"); exit(1); }
    memcpy(to, code->bytes, (size_t)code->byteCount);
    program->code = code;
    program->textureCount = shader->textureCount;
    if (shader->textureCount) {
        uint64_t *states = takeAgx(&data, (uint32_t)shader->textureCount * 24, 64, &program->textures), *looks = takeAgx(&data, (uint32_t)shader->textureCount * 8 + 8, 64, &program->samplers);
        *looks++ = AGX_TEXEL_SAMPLER;
        for (int index = 0; index < shader->textureCount; index++) { const Sample *one = sampleOf(shader, (uint32_t)index); memcpy(states + index * 3, described[one - samples].state, 24); looks[index] = described[one - samples].sampler; }
    }
    program->numbers = seen;
}

static const float (*cornersOf(int isCorner))[8] { // where makeAll has put them, for the other chip
    static const float whole[3][8] = { { -1, -1, 0, 1, -1.13f, 1.61f, -0.72f, 1.07f }, { 3 * 1.5f, -1.5f, 0.2f, 1.5f, 3.33f, -0.41f, 1.92f, -2.6f }, { -0.8f, 3 * 0.8f, 0.1f, 0.8f, 0.52f, -2.32f, 0.94f, 1.7f } };
    static float small[LANES * 3][8];
    static const float around[3][2] = { { -0.4f, -0.4f }, { 0.45f, -0.35f }, { 0, 0.45f } };
    if (!isCorner) return whole;
    for (int y = 0; y < HEIGHT; y++) for (int x = 0; x < WIDTH; x++) for (int corner = 0; corner < 3; corner++) {
        float *to = small[laneOf(x, y) * 3 + corner];
        to[0] = ((float)x + 0.5f + around[corner][0]) / (WIDTH / 2) - 1; to[1] = ((float)y + 0.5f + around[corner][1]) / (HEIGHT / 2) - 1; to[2] = 0; to[3] = 1;
        memcpy(to + 4, cornerValues[laneOf(x, y)], 16);
    }
    return (const float (*)[8])small;
}

static int makeJob(const char *path) {
    static AgxJob agx;
    programs.here = calloc(1, PIECE); data.here = calloc(1, PIECE);
    agx.mark = 0x41475854; agx.count = job->count; agx.resultPlace = 0x40000; agx.resultBytes = job->count * PICTURE_BYTES;
    data.used = 0x4000;         // before it: the scissor
    ((uint32_t *)data.here)[0] = WIDTH; ((uint32_t *)data.here)[1] = HEIGHT; ((uint32_t *)data.here)[3] = bitsOf(1);
    uint64_t corners[2] = { putData(cornersOf(0), 3 * 32), putData(cornersOf(1), LANES * 3 * 32) };
    data.used = agx.resultPlace + agx.resultBytes;
    placeSamples();
    int drawnCount = 0;
    for (uint32_t index = 0; index < job->count; index++) {
        const Drawn *one = &drawn[index];
        AgxAttribute attributes[2];
        static uint8_t isFlat[64];
        memset(isFlat, one->isCorner, sizeof isFlat);
        AgxCode pixels = codeOf(one, 1, attributes), cornerCode = codeOf(one, 0, attributes);
        if (pixels.problem || cornerCode.problem) { printf("%s\n", pixels.problem ? pixels.problem : cornerCode.problem); continue; }
        AgxDrawing drawing = { .isFlat = isFlat, .viewport = { WIDTH / 2, HEIGHT / 2, WIDTH / 2, HEIGHT / 2 }, .depthHalf = 1, .width = 256, .height = 256, .cutsArea = 1, .mode = GL_TRIANGLES, .count = one->isCorner ? LANES * 3 : 3, .copies = 1, .isFrontRight = 1, .seesColor = 1 };
        uint64_t results = DATA + agx.resultPlace + index * PICTURE_BYTES, seen;
        prepare(&drawing.pixels, &pixels, one->program.pixelShader, one->program.uniforms, results, 0);
        prepare(&drawing.corners, &cornerCode, one->program.cornerShader, one->program.uniforms, results, corners[one->isCorner]);
        uint32_t *list = takeAgx(&data, 256, 64, &seen);
        endAgxList(addAgxDrawing(beginAgxList(list, &data), &drawing, &programs, &data));
        agx.commands[index] = seen;
        drawnCount++;
    }
    agx.programBytes = (programs.used + 0x7FFF) & ~0x3FFFu; agx.dataBytes = (data.used + 0x7FFF) & ~0x3FFFu;      // the chip reads ahead
    printf("the last page of data ends %u bytes after what is used\n", agx.dataBytes - data.used);
    FILE *file = fopen(path, "wb");
    if (!file || fwrite(&agx, sizeof agx, 1, file) != 1 || fwrite(programs.here, agx.programBytes, 1, file) != 1 || fwrite(data.here, agx.dataBytes, 1, file) != 1 || fclose(file)) { perror(path); return 1; }
    printf("%d drawings, %u bytes of programs, %u of data\n", drawnCount, agx.programBytes, agx.dataBytes);
    return 0;
}

int main(int count, char **arguments) {
    if (count < 2) { fprintf(stderr, "usage: agxshaders words | make FILE | check FILE\n"); return 2; }
    int hasFile = strcmp(arguments[1], "words") != 0;
    if (count == 3 + hasFile) readTrials(arguments[2 + hasFile]);      // other shaders, one to a line
    makeAll();
    if (strcmp(arguments[1], "make") == 0) return makeJob(arguments[2]);
    if (strcmp(arguments[1], "check") == 0) return checkResults(arguments[2]);
    for (uint32_t index = 0; index < job->count; index++) for (int isPixels = 0; isPixels < 2; isPixels++) {
        AgxAttribute attributes[2];
        if (isPixels == drawn[index].isCorner) continue;
        AgxCode code = codeOf(&drawn[index], isPixels, attributes);
        printf("TRIAL %u %s\n%s ", index, drawn[index].trial->body, isPixels ? "PIXELS" : "CORNERS");
        if (code.problem) { printf("PROBLEM %s\n", code.problem); continue; }
        printf("registers %d numbers %d bound %d ", code.registerCount, code.numberCount, code.boundCount);
        for (int byte = 0; byte < code.byteCount; byte++) printf("%02x", code.bytes[byte]);
        printf("\n");
        freeAgxCode(&code);
    }
    return 0;
}
