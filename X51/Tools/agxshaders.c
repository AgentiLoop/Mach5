// The programs AgxCode.c writes for the M1's graphics chip, for a disassembler: those that Tools/gpushaders.c tries, one line each.
#define main gpushadersMain
#include "gpushaders.c"
#undef main
#include "AgxCode.h"

static void show(const char *what, const AgxCode *code) {
    if (code->problem) { printf("%s PROBLEM %s\n", what, code->problem); return; }
    printf("%s registers %d numbers %d bound %d ", what, code->registerCount, code->numberCount, code->boundCount);
    for (int index = 0; index < code->byteCount; index++) printf("%02x", code->bytes[index]);
    printf("\n");
}
int main(void) {
    static const char pixelHead[] = "#version 300 es\nprecision highp float; precision highp int; in vec4 v; uniform float list[5]; out vec4 o;\n";
    static const char cornerHead[] = "#version 300 es\nprecision highp int; in vec4 place; in vec4 v; uniform float list[5]; flat out vec4 o;\n";
    for (int which = 0; which < trialCount; which++) for (int isPixels = 0; isPixels < 2; isPixels++) {
        static char text[1 << 16];
        if (!isPixels && trials[which].isOnlyPixels) continue;
        snprintf(text, sizeof text, "%s%s", isPixels ? pixelHead : cornerHead, trials[which].body);
        if (!isPixels) { char *end = strrchr(text, '}'); snprintf(end, 40, " gl_Position = place; }"); }
        printf("TRIAL %d %s\n", which, trials[which].body);
        Shader *shader = readOrStop(text, isPixels);
        int links[64], count = 0;
        uint8_t flat[64] = { 0 };
        const ShaderField *field = isPixels ? shader->inputs : shader->outputs;
        for (; field; field = field->next) if (strcmp(field->name, isPixels ? "v" : "o") == 0) for (; count < 4; count++) links[count] = (isPixels ? shader->inputRegisters : shader->outputRegisters)[field->slot + count];
        AgxCode code;
        if (isPixels) {
            AgxTarget target = { .isThere = 1, .isMemory = 1, .mask = 15, .format = AgxWords };
            code = agxPixels(shader, links, flat, count, &target, 1);
        } else {
            AgxAttribute attributes[2];
            for (int one = 0; one < 2; one++) {
                attributes[one] = (AgxAttribute){ { -1, -1, -1, -1 }, 0x1406, 4, 0, 0, 32, 0 };
                for (field = shader->inputs; field; field = field->next) if (strcmp(field->name, one ? "v" : "place") == 0) for (int channel = 0; channel < 4; channel++) attributes[one].registers[channel] = shader->inputRegisters[field->slot + channel];
            }
            code = agxCorners(shader, attributes, 2, links, count, 0);
        }
        show(isPixels ? "PIXELS" : "CORNERS", &code);
        freeAgxCode(&code);
        freeShader(shader);
    }
}
