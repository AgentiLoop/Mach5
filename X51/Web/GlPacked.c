// Textures that come packed, four by four pixels in a block of 8 or 16 bytes: S3TC (also called DXT and BC1 to BC3) and
// RGTC (BC4 and BC5). They are unpacked when they come, so whatever draws with them knows nothing of it.
#include <string.h>
#include "Gl.h"

enum { ColorsOnly, ColorsOrNothing, ColorsAndAlpha, ColorsAndSteps, OneChannel, TwoChannels };
static const struct { int format, extension, how; } kinds[] = {
    { 0x83F0, GL_PACKED_S3TC, ColorsOnly }, { 0x83F1, GL_PACKED_S3TC, ColorsOrNothing }, { 0x83F2, GL_PACKED_S3TC, ColorsAndAlpha }, { 0x83F3, GL_PACKED_S3TC, ColorsAndSteps },
    { 0x8C4C, GL_PACKED_CURVED, ColorsOnly }, { 0x8C4D, GL_PACKED_CURVED, ColorsOrNothing }, { 0x8C4E, GL_PACKED_CURVED, ColorsAndAlpha }, { 0x8C4F, GL_PACKED_CURVED, ColorsAndSteps },
    { 0x8DBB, GL_PACKED_RGTC, OneChannel }, { 0x8DBC, GL_PACKED_RGTC, OneChannel }, { 0x8DBD, GL_PACKED_RGTC, TwoChannels }, { 0x8DBE, GL_PACKED_RGTC, TwoChannels }
};
#define KINDS (int)(sizeof kinds / sizeof kinds[0])

static int kindOf(int format) { for (int index = 0; index < KINDS; index++) if (kinds[index].format == format) return index; return -1; }
int packedExtension(int format) { int kind = kindOf(format); return kind < 0 ? 0 : kinds[kind].extension; }
int packedFormats(const Gl *gl, double *formats) {
    int count = 0;
    for (int index = 0; index < KINDS; index++) if (gl->packedKinds & kinds[index].extension) formats[count++] = kinds[index].format;
    return count;
}
double packedLength(int format, int width, int height, int depth) {
    int how = kinds[kindOf(format)].how;
    return (double)((width + 3) / 4) * ((height + 3) / 4) * depth * (how == ColorsOnly || how == ColorsOrNothing || how == OneChannel ? 8 : 16);
}

static void unpackColors(const uint8_t *from, int how, uint32_t to[16]) {
    unsigned ends[2] = { from[0] | (unsigned)from[1] << 8, from[2] | (unsigned)from[3] << 8 };
    uint32_t choices[4] = { 0, 0, 0, 0 };
    int hasFour = ends[0] > ends[1] || how == ColorsAndAlpha || how == ColorsAndSteps;
    for (int channel = 0; channel < 3; channel++) {
        unsigned both[2];
        for (int end = 0; end < 2; end++) {
            unsigned own = ends[end] >> (channel == 0 ? 11 : channel == 1 ? 5 : 0) & (channel == 1 ? 63 : 31);
            both[end] = channel == 1 ? own << 2 | own >> 4 : own << 3 | own >> 2;
        }
        choices[0] |= both[0] << 8 * channel;
        choices[1] |= both[1] << 8 * channel;
        choices[2] |= (hasFour ? (2 * both[0] + both[1] + 1) / 3 : (both[0] + both[1] + 1) / 2) << 8 * channel;
        if (hasFour) choices[3] |= (both[0] + 2 * both[1] + 1) / 3 << 8 * channel;
    }
    for (int choice = 0; choice < 4; choice++) if (choice < 3 || hasFour || how != ColorsOrNothing) choices[choice] |= 0xFF000000;
    for (int pixel = 0; pixel < 16; pixel++) to[pixel] = choices[from[4 + pixel / 4] >> pixel % 4 * 2 & 3];
}

// Two ends and what is between them: from 0 to 1, or with a sign from -1.
static void unpackSteps(const uint8_t *from, int hasSign, float to[16]) {
    float choices[8];
    int ends[2], least = hasSign ? -127 : 0, most = hasSign ? 127 : 255;
    for (int end = 0; end < 2; end++) { ends[end] = hasSign ? (int8_t)from[end] : from[end]; if (ends[end] < least) ends[end] = least; }
    int steps = ends[0] > ends[1] ? 7 : 5;
    for (int choice = 0; choice < 8; choice++) {
        float value = choice < 2 ? (float)ends[choice] : choice <= steps ? (float)((steps + 1 - choice) * ends[0] + (choice - 1) * ends[1]) / (float)steps : choice == 6 ? (float)least : (float)most;
        choices[choice] = value / (float)most;
    }
    uint64_t bits = 0;
    for (int index = 0; index < 6; index++) bits |= (uint64_t)from[2 + index] << 8 * index;
    for (int pixel = 0; pixel < 16; pixel++) to[pixel] = choices[bits >> 3 * pixel & 7];
}

void readPacked(Plane *plane, int x, int y, int z, int width, int height, int depth, const uint8_t *from) {
    int how = kinds[kindOf(plane->format)].how, hasSign = plane->store == StoreFloats;
    for (int layer = z; layer < z + depth; layer++) for (int down = 0; down < height; down += 4) for (int across = 0; across < width; across += 4) {
        uint32_t colors[16];
        float steps[2][16];
        if (how == OneChannel || how == TwoChannels) for (int channel = 0; channel <= how - OneChannel; channel++, from += 8) unpackSteps(from, hasSign, steps[channel]);
        else {
            const uint8_t *alpha = from;
            if (how == ColorsAndAlpha || how == ColorsAndSteps) from += 8;
            unpackColors(from, how, colors);
            from += 8;
            if (how == ColorsAndSteps) unpackSteps(alpha, 0, steps[0]);
            if (from - alpha == 16) for (int pixel = 0; pixel < 16; pixel++) colors[pixel] = (colors[pixel] & 0xFFFFFF) | (how == ColorsAndSteps ? byteOf(steps[0][pixel]) : (alpha[pixel / 2] >> pixel % 2 * 4 & 15u) * 17) << 24;
        }
        for (int row = 0; row < 4 && down + row < height; row++) for (int column = 0; column < 4 && across + column < width; column++) {
            size_t place = placeIn(plane, x + across + column, y + down + row, layer);
            int pixel = row * 4 + column;
            if (how < OneChannel) plane->bytes[place] = colors[pixel];      // of sRGB they are kept as they are
            else if (hasSign) for (int channel = 0; channel <= how - OneChannel; channel++) plane->floats[place * 4 + (size_t)channel] = steps[channel][pixel];
            else plane->bytes[place] = 0xFF000000 | byteOf(steps[0][pixel]) | (how == TwoChannels ? byteOf(steps[1][pixel]) << 8 : 0);
        }
    }
}
