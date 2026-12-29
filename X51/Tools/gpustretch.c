// Makes X51/Gpu/Stretch.h: the program with which the Raspberry Pi 5's GPU stretches the picture to the monitor (Gpu/gpu.c). It
// gives what stretchRow and bringRowsToGlass of Kernel/RaspberryPi/Display.c give, bit by bit, as those draw what is beside it.
// Runs on the Mac:
//   cd X51; clang -w -IWeb -IWeb/include -IShared -o /tmp/gpustretch Tools/gpustretch.c Web/GpuCode.c Web/GpuTexture.c Web/Gl.c Web/Shader.c Web/ShaderRun.c Web/Text.c -Wl,-dead_strip && /tmp/gpustretch > Gpu/Stretch.h
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "GpuCode.h"

// In the order of their use in gpu.c. Places are 65536ths of a pixel of the picture; rows and starts are in pixels.
static const char *const names[] = { "firstX", "firstY", "stepX", "stepY", "lastX", "lastY", "whole", "fromRow", "toRow", "toStart", "width" };
#define NAMES (int)(sizeof names / sizeof names[0])
static const char text[] = "#version 310 es\n"
    "layout(local_size_x = 16) in;\n"
    "layout(std430, binding = 0) readonly buffer From { uint from[]; };\n"
    "layout(std430, binding = 1) writeonly buffer To { uint to[]; };\n"
    "uniform int firstX, firstY, stepX, stepY, lastX, lastY, whole, fromRow, toRow, toStart, width;\n"
    "uint mixed(uint one, uint other, uint weight) {\n"
    "    uint less = 256u - weight;\n"
    "    return ((one & 0xFF00FFu) * less + (other & 0xFF00FFu) * weight) >> 8 & 0xFF00FFu | ((one >> 8 & 0xFF00FFu) * less + (other >> 8 & 0xFF00FFu) * weight) & 0xFF00FF00u;\n"
    "}\n"
    "void main() {\n"
    "    ivec2 at = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (at.x < width) {\n"
    "        int x = clamp(firstX + at.x * stepX, 0, lastX) & whole, y = clamp(firstY + at.y * stepY, 0, lastY) & whole, place = (y >> 16) * fromRow + (x >> 16);\n"
    "        uint across = uint(x >> 8 & 255), down = uint(y >> 8 & 255);\n"
    "        uint color = mixed(mixed(from[place], from[place + 1], across), mixed(from[place + fromRow], from[place + fromRow + 1], across), down);\n"
    "        to[toStart + at.y * toRow + at.x] = color << 24 | color << 8 & 0xFF0000u | color >> 8 & 0xFF00u | color >> 24;\n"
    "    }\n"
    "}\n";

int main(void) {
    Shader *shader = readShader(text, ComputeShader, 3);
    if (shader->problem) { fprintf(stderr, "gpustretch: %s\n", shader->problem); return 1; }
    GpuCode code = translateKernel(shader);
    if (code.problem || code.usesAside || code.readsUniforms) { fprintf(stderr, "gpustretch: %s\n", code.problem ? code.problem : "it wants more than the driver has"); return 1; }
    // What is worked out ahead of time has to be one of the uniforms itself or always the same: the driver calculates nothing.
    Word uniforms[2][64] = { { { 0 } } }, *same[2];
    int slots[NAMES];
    for (int index = 0; index < NAMES; index++) {
        slots[index] = -1;
        for (const ShaderField *field = shader->uniforms; field; field = field->next) if (strcmp(field->name, names[index]) == 0) slots[index] = field->slot;
        if (slots[index] < 0) { fprintf(stderr, "gpustretch: %s is not used\n", names[index]); return 1; }
        for (int turn = 0; turn < 2; turn++) uniforms[turn][slots[index]].i = 1000003 * (index + 1) + turn * 77777 * (index + 3);
    }
    for (int turn = 0; turn < 2; turn++) {
        Word (*registers)[LANES] = calloc((size_t)shader->registerCount + 1, sizeof *registers);
        same[turn] = calloc((size_t)shader->sameCount + 1, sizeof(Word));
        prepareShader(shader, uniforms[turn], same[turn], registers);
    }
    printf("// Made by Tools/gpustretch.c. Not to be edited.\n#define STRETCH_WAYS %uu     // the last bits of its address\nstatic const uint64_t stretchProgram[] = {\n", (unsigned)code.isFourWay | (code.isInParts ? 0u : 2u));
    for (int index = 0; index < code.wordCount; index++) printf("%s0x%016llXull,%s", index % 4 ? " " : "    ", (unsigned long long)code.words[index], index % 4 == 3 || index == code.wordCount - 1 ? "\n" : "");
    printf("};\nenum { ");
    for (int index = 0; index < NAMES; index++) printf("Stretch%c%s, ", names[index][0] - 32, names[index] + 1);
    printf("StretchFrom, StretchFromWords, StretchTo, StretchToWords, StretchNothing, StretchConstant };\n// The numbers it takes, one after another: which of these, or itself.\nstatic const struct { uint32_t kind, value; } stretchNumbers[] = {\n");
    for (int index = 0; index < code.numberCount; index++) {
        GpuNumber number = code.numbers[index];
        const char *kind = NULL;
        uint32_t value = 0;
        int which = -1;
        if (number.kind == GpuConstant) { kind = "Constant"; value = number.value; }
        if (number.kind == GpuStorage) kind = number.value ? "To" : "From";
        if (number.kind == GpuStorageWords) kind = number.value ? "ToWords" : "FromWords";
        if (number.kind == GpuNothing) kind = "Nothing";
        if (number.kind == GpuUniform || number.kind == GpuSame) {
            Word one = number.kind == GpuSame ? same[0][number.value] : uniforms[0][number.value], other = number.kind == GpuSame ? same[1][number.value] : uniforms[1][number.value];
            for (int name = 0; name < NAMES; name++) if (uniforms[0][slots[name]].u == one.u && uniforms[1][slots[name]].u == other.u) which = name;
            if (which < 0 && one.u == other.u) { kind = "Constant"; value = one.u; }
        }
        if (which >= 0) printf("    { Stretch%c%s, 0 },\n", names[which][0] - 32, names[which] + 1);
        else if (kind) printf("    { Stretch%s, 0x%Xu },\n", kind, value);
        else { fprintf(stderr, "gpustretch: number %d is of kind %d, which the driver does not know\n", index, number.kind); return 1; }
    }
    printf("};\n");
    fprintf(stderr, "%d instructions, %d numbers, %d registers\n", code.wordCount, code.numberCount, code.registerCount);
    return 0;
}
