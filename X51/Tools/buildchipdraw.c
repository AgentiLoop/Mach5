// Makes Kernel/AppleSilicon/ChipDraw.h: the one program with which the M1's graphics chip draws what draw lists say, and brings
// it to the glass, with the commands around it. The kernel puts in how many there are, how large it is, and where.
// Runs on the Mac: Tools/buildchipdraw.sh. What a pixel becomes is as in Sources/Mach5Raster/Mach5Raster.c, to the last bit but where
// a root is taken. A pixel is four bytes: alpha, red, green, blue. Numbers are 0 to 255 until the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "AgxList.h"
#include "AgxTexture.h"

#define PROGRAMS    0x1100000000ull
#define DATA        0x2000000000ull
#define TABLES      0x2100000000ull     // of 64 bytes for each command
#define MEMORY      0x2200000000ull     // all that pictures can be in
#define SETS        4
#define SET_STEP    0x4000u             // of data, and of programs behind the first of these steps, which has their instructions
#define TABLE_STEP  0x100000u
#define ANY         1021                // stands for as much as there is
#define COUNT_MARK  0x2BADC0DEu
#define SIZE_MARK   (32 * 0x1235)

static const char cornerText[] = "#version 300 es\nprecision highp float; precision highp int; uniform uint table[1021]; flat out uvec4 a, b, c, d;\n"
    "void main() { int n = gl_InstanceID * 16, i = gl_VertexID; a = uvec4(table[n], table[n + 1], table[n + 2], table[n + 3]); b = uvec4(table[n + 4], table[n + 5], table[n + 6], table[n + 7]);\n"
    "c = uvec4(table[n + 8], table[n + 9], table[n + 10], table[n + 11]); d = uvec4(table[n + 12], table[n + 13], table[n + 14], table[n + 15]);\n"
    "bool right = i == 1 || i == 2 || i == 4, below = i == 2 || i == 4 || i == 5;\n"
    "gl_Position = vec4(float(right ? a.y & 65535u : a.x & 65535u) / 8192.0 - 1.0, float(below ? a.y >> 16 : a.x >> 16) / 8192.0 - 1.0, 0.0, 1.0); }";
// a: left and top, right and bottom, kind | which row << 4 | how many rows (1, 2 or 4) are one here << 6 | opacity << 8 | radius << 16, width and height. b: where it begins across and down, the first
// byte of its source, and bytes in a row of that. c: two colors, width and height of the source, step across. d: step down, where the light is, the pointer.
static const char pixelText[] = "#version 300 es\nprecision highp float; precision highp int; uniform uint memory[1021]; flat in uvec4 a, b, c, d; layout(location = 0) out vec4 o; layout(location = 1) out vec4 k;\n"
    "vec4 partsOf(uint w) { return vec4(float(w & 255u), float((w >> 8) & 255u), float((w >> 16) & 255u), float(w >> 24)); }\n"
    "vec4 scaled(vec4 p, float by) { return floor(p * by / 255.0 + 0.5); }\n"
    "vec4 mixed(vec4 one, vec4 other, float part) { return scaled(one, 255.0 - part) + scaled(other, part); }\n"
    "vec4 pixelAt(int x, int y) { return partsOf(memory[int((b.z + uint(y) * b.w) >> 2) + x]); }\n"
    "void main() { int x = int(gl_FragCoord.x) - int(b.x), y = (int(gl_FragCoord.y) << int((a.z >> 6) & 3u)) + int((a.z >> 4) & 3u) - int(b.y), kind = int(a.z & 15u), radius = int(a.z >> 16), wide = int(a.w & 65535u), high = int(a.w >> 16);\n"
    "float opacity = float((a.z >> 8) & 255u), cover = 255.0; bool isRound = kind < 6 && radius > 0 && (y < radius || y >= high - radius), stays = false; vec4 p;\n"
    "if (isRound) { int m = x < radius ? radius - 1 - x : x >= wide - radius ? x - (wide - radius) : -1, n = y < radius ? radius - 1 - y : y - (high - radius);\n"
    "  if (m >= 0) { vec2 q = vec2(float(m) + 0.5, float(n) + 0.5); cover = floor(clamp(float(radius) - sqrt(q.x * q.x + q.y * q.y) + 0.5, 0.0, 1.0) * 255.0 + 0.5); } }\n"
    "if (kind == 1) { p = scaled(partsOf(c.x), cover); stays = !isRound && opacity == 255.0; }\n"
    "else if (kind == 2) { p = pixelAt(x, y); stays = true; }\n"
    "else if (kind == 3) p = scaled(pixelAt(x, y), floor(opacity * cover / 255.0 + 0.001));\n"
    "else if (kind == 4) { ivec2 step = ivec2(int(c.w), int(d.x)), last = ivec2(int(c.z & 65535u), int(c.z >> 16)) - 1, at = max(step * ivec2(x, y) + step / 2 - 32768, ivec2(0)), one = min(at >> 16, last), other = min((at >> 16) + 1, last);\n"
    "  vec2 part = vec2((at >> 8) & 255);\n"
    "  p = mixed(mixed(pixelAt(one.x, one.y), pixelAt(other.x, one.y), part.x), mixed(pixelAt(one.x, other.y), pixelAt(other.x, other.y), part.x), part.y); p = scaled(p, floor(opacity * cover / 255.0 + 0.001)); }\n"
    "else if (kind == 5) { int reach = int(c.z & 65535u);\n"
    "  if (reach > 0) { float portion = high > 1 ? float(y) / float(high - 1) : 0.0, across = float(x - int(d.y)) / float(reach), away = float(y - int(d.z)) / float(reach), near = 1.0 - across * across - away * away, light = near > 0.0 ? near * near * opacity / 255.0 : 0.0;\n"
    "    int s = x ^ y; float threshold = (float((s & 1) * 32 + (y & 1) * 16 + (s & 2) * 4 + (y & 2) * 2 + ((s & 4) >> 1) + ((y & 4) >> 2)) + 0.5) / 64.0; vec4 one = partsOf(c.x), level = one + (partsOf(c.y) - one) * portion;\n"
    "    p = floor(level + (255.0 - level) * light + threshold); p.x = 255.0; stays = true; }\n"
    "  else p = scaled(scaled(mixed(partsOf(c.x), partsOf(c.y), high > 1 ? float(uint(y) * 255u / uint(high - 1)) : 0.0), opacity), cover); }\n"
    "else if (kind == 6) { uint place = b.z + uint(y) * b.w + uint(x); p = scaled(partsOf(c.x), float((memory[int(place >> 2)] >> ((place & 3u) * 8u)) & 255u)); }\n"
    "else if (kind == 7) { vec2 m = vec2(float(x), float(y)) + 0.5, n = min(m, vec2(float(wide), float(high)) - m), far = max(vec2(0.0), float(radius) - n); float s = 1.0 - sqrt(far.x * far.x + far.y * far.y) / float(radius);\n"
    "  p = s > 0.0 ? scaled(partsOf(c.x), floor(s * s * (3.0 - 2.0 * s) * 255.0 + 0.5)) : vec4(0.0); }\n"
    "else { p = pixelAt(x, y); ivec2 q = ivec2(x - int(d.y), y - int(d.z)); int size = int(c.z);\n"         // to the glass, with the pointer above
    "  if (q.x >= 0 && q.y >= 0 && q.x < size && q.y < size) { vec4 over = partsOf(memory[int(d.w >> 2) + q.y * size + q.x]); if (over.x > 0.0) p = min(over + floor(p * (255.0 - over.x) / 255.0 + 0.001), 255.0); }\n"
    "  if (kind == 8) { uvec3 v = uvec3(uint(p.y), uint(p.z), uint(p.w)); v = v << 2 | v >> 6; p = partsOf(v.x << 20 | v.y << 10 | v.z); } else p = p.wzyx; stays = true; }\n"
    "o = p / 255.0; k = vec4(stays ? 0.0 : (255.0 - p.x) / 255.0); }";

static void stop(const char *what) { fprintf(stderr, "buildchipdraw: %s\n", what); exit(1); }

static Shader *readOrStop(const char *text, enum ShaderKind kind) {
    Shader *shader = readShader(text, kind, 1);
    if (shader->problem) stop(shader->problem);
    int changed = 0;            // the bounds of its one array go
    for (int index = 0; index < shader->sameCount - shader->beforeCount; index++) if (shader->sameStart[index].u == ANY - 1) { shader->sameStart[index].u = 0x3FFFFFFF; changed++; }
    if (changed != 1) stop("the bounds of the array are not where they were");
    for (int part = 0; part < 2; part++) for (int index = 0; index < (part ? shader->beforeCount : shader->stepCount); index++) {
        Step *step = &(part ? shader->before : shader->steps)[index];
        if (step->doing == DoUniformAt) { if (step->extra) stop("the array is not the first uniform"); step->c = 0; step->d = 0x4000; }
        else if (step->doing == DoUniform) stop("there is another uniform");
    }
    return shader;
}

static uint8_t programBytes[(SETS + 1) * SET_STEP], dataBytes[SETS * SET_STEP];
static AgxPiece programs = { programBytes, PROGRAMS, 0, SET_STEP }, data;

static uint64_t putCode(const AgxCode *code) {
    uint64_t seen;
    if (code->problem) stop(code->problem);
    void *to = takeAgx(&programs, (uint32_t)code->byteCount + 64, 128, &seen);
    if (!to) stop("the programs are too long");
    memcpy(to, code->bytes, (size_t)code->byteCount);
    return seen;
}
static uint64_t putNumbers(const AgxCode *code, const Shader *shader, uint64_t array) {
    uint64_t seen;
    Word *same = NULL;
    if (shader) {
        Word none[4] = { { 0 } }, (*registers)[LANES] = calloc((size_t)shader->registerCount + 1, sizeof *registers);
        same = calloc((size_t)shader->sameCount + 1, sizeof *same);
        prepareShader(shader, none, same, registers);
    }
    uint32_t *numbers = takeAgx(&data, (uint32_t)(code->firstNumber + code->numberCount) * 4 + 16, 64, &seen);
    if (!numbers) stop("too much data");
    ((uint64_t *)(void *)numbers)[AgxNumbersPlace] = seen + (uint32_t)code->firstNumber * 4;
    ((uint64_t *)(void *)numbers)[AgxUniformsPlace] = array;
    for (int index = 0; index < code->numberCount; index++) {
        const GpuNumber *number = &code->numbers[index];
        uint32_t *to = &numbers[code->firstNumber + index];
        switch ((int)number->kind) {
        case GpuConstant: *to = number->value; break;
        case GpuSame: *to = same[number->value].u; break;
        case GpuScaleZ: case GpuOffsetZ: *to = 0x3F000000; break;
        case AgxClearColor: *to = 0; break;
        default: stop("a number of a kind it does not know");
        }
    }
    return seen;
}
static uint32_t offsetOf(uint32_t mark, uint32_t bits) { // the only word like that
    uint32_t found = 0, count = 0;
    for (uint32_t at = 0; at < data.used; at += 4) { uint32_t word; memcpy(&word, data.here + at, 4); if ((word & bits) == mark) { found = at; count++; } }
    if (count != 1) stop("a mark is not there once");
    return found;
}
static void printBytes(const char *name, const uint8_t *bytes, uint32_t count) {
    printf("static const uint32_t %s[] = {", name);
    for (uint32_t at = 0; at < count; at += 4) { uint32_t word; memcpy(&word, bytes + at, 4); printf("%s0x%X,", at % 64 ? "" : "\n", (unsigned)word); }
    printf("\n};\n");
}

int main(void) {
    Shader *corner = readOrStop(cornerText, CornerShader), *pixel = readOrStop(pixelText, PixelShader);
    int links[2][16], count = 0;
    uint8_t isFlat[16];
    for (const ShaderField *to = pixel->inputs; to; to = to->next) for (const ShaderField *from = corner->outputs; from; from = from->next) if (strcmp(from->name, to->name) == 0)
        for (int index = 0; index < 4; index++) if (pixel->inputRegisters[to->slot + index] >= 0) { links[0][count] = corner->outputRegisters[from->slot + index]; links[1][count] = pixel->inputRegisters[to->slot + index]; isFlat[count++] = 1; }
    const AgxTarget target = { .isThere = 1, .format = AgxBytes, .mask = 15 }, mixing = { .isThere = 1, .format = AgxBytes, .mask = 15, .blends = 1, .equation = { 0x8006, 0x8006 }, .from = { 1, 1 }, .to = { 0x88F9, 0x88F9 } };
    AgxCode corners = agxCorners(corner, NULL, 0, links[0], count, 0), pixels = agxPixels(pixel, links[1], isFlat, count, &mixing, 1, (AgxSamples){ .count = 1 });
    AgxCode brings = agxTileBegin(&target, 1, 1, 1), clears = agxTileBegin(&target, 1, 0, 1), ends = agxTileEnd(&target, 1, 1);
    uint64_t places[5] = { putCode(&corners), putCode(&pixels), putCode(&brings), putCode(&clears), putCode(&ends) };
    uint32_t codeBytes = programs.used, setPrograms = 0, setData = 0, offsets[7] = { 0 }, begins[2] = { 0 }, needs[3] = { 0 }, end = 0;
    fprintf(stderr, "corners: %d bytes, %d registers; pixels: %d bytes, %d registers, %d numbers; %d links\n", corners.byteCount, corners.registerCount, pixels.byteCount, pixels.registerCount, pixels.numberCount, count);
    for (uint32_t set = 0; set < SETS; set++) {
        uint64_t scissor, seen[2], samplerSeen, listSeen;
        programs = (AgxPiece){ programBytes + (set + 1) * SET_STEP, PROGRAMS + (set + 1) * SET_STEP, 0, SET_STEP };
        data = (AgxPiece){ dataBytes + set * SET_STEP, DATA + set * SET_STEP, 0, SET_STEP };
        uint32_t *cut = takeAgx(&data, 32, 64, &scissor);       // the scissor, and behind it a depth bias of 0
        cut[3] = 0x3F800000;
        AgxLayout rows = { .width = 1, .height = 1, .slices = 1, .levels = 1, .texelBytes = 4, .rowBytes = 16, .samples = 1 };
        uint64_t *looks = takeAgx(&data, 24, 64, &seen[0]), *aims = takeAgx(&data, 24, 64, &seen[1]), *samplers = takeAgx(&data, 16, 64, &samplerSeen);
        describeAgxTexture(&rows, 0, GpuBytes, SamplerFlat, HolderFloat, 0, 0, 0, looks);
        rows.rowBytes = 4;
        describeAgxTarget(&rows, 0, GpuBytes, HolderFloat, 0, 0, aims);
        samplers[0] = samplers[1] = AGX_TEXEL_SAMPLER;
        AgxDrawing drawing = { .corners = { .code = &corners, .place = places[0], .numbers = putNumbers(&corners, corner, TABLES + set * TABLE_STEP) }, .pixels = { .code = &pixels, .place = places[1], .numbers = putNumbers(&pixels, pixel, MEMORY) },
            .isFlat = isFlat, .viewport = { 8192, 8192, 8192, 8192 }, .depthHalf = 1, .width = SIZE_MARK, .height = SIZE_MARK + 32, .cutsArea = 1, .mode = GL_TRIANGLES, .count = 6, .copies = COUNT_MARK, .samples = 1, .pixelBytes = 8, .isFrontRight = 1, .seesColor = 1 };
        AgxProgram bring = { .code = &brings, .place = places[2], .numbers = putNumbers(&brings, NULL, 0), .textures = seen[0], .samplers = samplerSeen, .textureCount = 1 }, clear = { .code = &clears, .place = places[3], .numbers = putNumbers(&clears, NULL, 0) },
            finish = { .code = &ends, .place = places[4], .numbers = putNumbers(&ends, NULL, 0), .textures = seen[1], .textureCount = 1 };
        uint32_t *list = takeAgx(&data, 512, 64, &listSeen);
        endAgxList(addAgxDrawing(beginAgxList(list, &data), &drawing, &programs, &data));
        begins[0] = (uint32_t)putAgxTileProgram(&bring, 8, 1, 0, &programs, &needs[0]) - (set + 1) * SET_STEP;
        begins[1] = (uint32_t)putAgxTileProgram(&clear, 8, 1, 0, &programs, &needs[1]) - (set + 1) * SET_STEP;
        end = (uint32_t)putAgxTileProgram(&finish, 8, 1, 1, &programs, &needs[2]) - (set + 1) * SET_STEP;
        const uint32_t now[7] = { (uint32_t)(scissor - data.seen), (uint32_t)(seen[0] - data.seen), (uint32_t)(seen[1] - data.seen), (uint32_t)(listSeen - data.seen), offsetOf(COUNT_MARK, ~0u), offsetOf(1u << 31 | (SIZE_MARK / 32 - 1), ~0u), offsetOf(SIZE_MARK / 32, ~0u) };
        if (set && memcmp(now, offsets, sizeof now) != 0) stop("the sets are not alike");
        memcpy(offsets, now, sizeof now);
        setPrograms = programs.used; setData = (data.used + 63) & ~63u;
    }
    printf("// Made by Tools/buildchipdraw.c. Do not change it by hand.\n");
    printf("#define CHIP_PROGRAMS 0x%llXull\n#define CHIP_DATA 0x%llXull\n#define CHIP_TABLES 0x%llXull\n#define CHIP_MEMORY 0x%llXull\n", PROGRAMS, DATA, TABLES, MEMORY);
    printf("#define CHIP_SETS %du\n#define CHIP_SET_STEP 0x%Xu\n#define CHIP_TABLE_STEP 0x%Xu\n#define CHIP_CODE_BYTES %uu\n#define CHIP_SET_PROGRAM_BYTES %uu\n#define CHIP_SET_DATA_BYTES %uu\n", SETS, SET_STEP, TABLE_STEP, (unsigned)codeBytes, (unsigned)setPrograms, (unsigned)setData);
    static const char *const names[] = { "SCISSOR", "LOOK", "AIM", "LIST", "COUNT", "WIDTH", "HEIGHT" };
    for (int index = 0; index < 7; index++) printf("#define CHIP_%s_AT 0x%Xu\n", names[index], (unsigned)offsets[index]);
    printf("#define CHIP_BRINGS 0x%Xu\n#define CHIP_CLEARS 0x%Xu\n#define CHIP_ENDS 0x%Xu\n#define CHIP_BRINGS_NEEDS 0x%Xu\n#define CHIP_CLEARS_NEEDS 0x%Xu\n#define CHIP_ENDS_NEEDS 0x%Xu\n", (unsigned)begins[0], (unsigned)begins[1], (unsigned)end, (unsigned)needs[0], (unsigned)needs[1], (unsigned)needs[2]);
    printf("#define CHIP_TILE_SETTINGS 0x%Xu\n", (unsigned)agxTileSettings(8, 1));
    printBytes("chipCode", programBytes, (codeBytes + 3) & ~3u);
    static uint8_t all[SETS * SET_STEP];
    for (uint32_t set = 0; set < SETS; set++) memcpy(all + set * setPrograms, programBytes + (set + 1) * SET_STEP, setPrograms);
    printBytes("chipSetPrograms", all, SETS * setPrograms);
    for (uint32_t set = 0; set < SETS; set++) memcpy(all + set * setData, dataBytes + set * SET_STEP, setData);
    printBytes("chipSetData", all, SETS * setData);
    return 0;
}
