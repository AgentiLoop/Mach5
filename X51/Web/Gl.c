// WebGL on the processor: pictures of all kinds, programs that belong together, and corners that
// become triangles that become pixels.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"

#define LARGEST_SIDE 8192
#define LARGEST_PLANE (512u << 20)  // bytes of one picture

void glFail(Gl *gl, int error) { if (!gl->error) gl->error = error; }

// MARK: - Pictures

void freePlane(Plane *plane) { if (plane->isOwner) forgetOnCard(plane->card, 0); free(plane->data); free(plane->stencil); memset(plane, 0, sizeof *plane); }

static const struct { int format; enum Store store; int channels, isCurved; } formats[] = {
    { GL_RGBA, StoreBytes, 4, 0 }, { GL_RGB, StoreBytes, 3, 0 }, { GL_LUMINANCE, StoreBytes, 4, 0 }, { GL_LUMINANCE_ALPHA, StoreBytes, 4, 0 }, { GL_ALPHA, StoreBytes, 4, 0 }, { GL_RED, StoreBytes, 1, 0 }, { GL_RG, StoreBytes, 2, 0 },
    { 0x8058, StoreBytes, 4, 0 }, { 0x8051, StoreBytes, 3, 0 }, { 0x8229, StoreBytes, 1, 0 }, { 0x822B, StoreBytes, 2, 0 }, { 0x8C43, StoreBytes, 4, 1 }, { 0x8C41, StoreBytes, 3, 1 }, { 0x8056, StoreBytes, 4, 0 }, { 0x8057, StoreBytes, 4, 0 }, { 0x8D62, StoreBytes, 3, 0 },
    { 0x8F97, StoreFloats, 4, 0 }, { 0x8F96, StoreFloats, 3, 0 }, { 0x8F95, StoreFloats, 2, 0 }, { 0x8F94, StoreFloats, 1, 0 }, { 0x8059, StoreFloats, 4, 0 },
    { 0x881A, StoreFloats, 4, 0 }, { 0x881B, StoreFloats, 3, 0 }, { 0x822F, StoreFloats, 2, 0 }, { 0x822D, StoreFloats, 1, 0 }, { 0x8814, StoreFloats, 4, 0 }, { 0x8815, StoreFloats, 3, 0 }, { 0x8230, StoreFloats, 2, 0 }, { 0x822E, StoreFloats, 1, 0 }, { 0x8C3A, StoreFloats, 3, 0 }, { 0x8C3D, StoreFloats, 3, 0 },
    { 0x8D7C, StoreWholes, 4, 0 }, { 0x8D8E, StoreWholes, 4, 0 }, { 0x8D76, StoreWholes, 4, 0 }, { 0x8D88, StoreWholes, 4, 0 }, { 0x8D70, StoreWholes, 4, 0 }, { 0x8D82, StoreWholes, 4, 0 }, { 0x906F, StoreWholes, 4, 0 }, { 0x8D7D, StoreWholes, 3, 0 }, { 0x8D8F, StoreWholes, 3, 0 }, { 0x8D77, StoreWholes, 3, 0 }, { 0x8D89, StoreWholes, 3, 0 }, { 0x8D71, StoreWholes, 3, 0 }, { 0x8D83, StoreWholes, 3, 0 },
    { 0x8237, StoreWholes, 2, 0 }, { 0x8238, StoreWholes, 2, 0 }, { 0x8239, StoreWholes, 2, 0 }, { 0x823A, StoreWholes, 2, 0 }, { 0x823B, StoreWholes, 2, 0 }, { 0x823C, StoreWholes, 2, 0 }, { 0x8231, StoreWholes, 1, 0 }, { 0x8232, StoreWholes, 1, 0 }, { 0x8233, StoreWholes, 1, 0 }, { 0x8234, StoreWholes, 1, 0 }, { 0x8235, StoreWholes, 1, 0 }, { 0x8236, StoreWholes, 1, 0 },
    { 0x83F0, StoreBytes, 3, 0 }, { 0x83F1, StoreBytes, 4, 0 }, { 0x83F2, StoreBytes, 4, 0 }, { 0x83F3, StoreBytes, 4, 0 }, { 0x8C4C, StoreBytes, 3, 1 }, { 0x8C4D, StoreBytes, 4, 1 }, { 0x8C4E, StoreBytes, 4, 1 }, { 0x8C4F, StoreBytes, 4, 1 },
    { 0x8DBB, StoreBytes, 1, 0 }, { 0x8DBC, StoreFloats, 1, 0 }, { 0x8DBD, StoreBytes, 2, 0 }, { 0x8DBE, StoreFloats, 2, 0 },      // packed
    { GL_DEPTH_COMPONENT, StoreDepth, 1, 0 }, { 0x81A5, StoreDepth, 1, 0 }, { 0x81A6, StoreDepth, 1, 0 }, { 0x8CAC, StoreDepth, 1, 0 }, { GL_DEPTH_STENCIL, StoreDepth, 2, 0 }, { 0x88F0, StoreDepth, 2, 0 }, { 0x8CAD, StoreDepth, 2, 0 }, { 0x8D48, StoreDepth, 2, 0 }
};

int findFormat(int format, int type, Plane *plane) {
    for (size_t index = 0; index < sizeof formats / sizeof formats[0]; index++) if (formats[index].format == format) {
        plane->store = formats[index].store;
        plane->channels = formats[index].channels;
        plane->isCurved = formats[index].isCurved;
        // WebGL 1 says by the type alone that there are floats in it.
        if (plane->store == StoreBytes && format < 0x8000 && (type == GL_FLOAT || type == GL_HALF_FLOAT || type == GL_HALF_FLOAT_OES)) plane->store = StoreFloats;
        return 1;
    }
    return 0;
}

static size_t sizeOfStore(enum Store store) { return store == StoreBytes || store == StoreDepth ? 4 : 16; }

int makePlane(Gl *gl, Plane *plane, int width, int height, int depth, int samples, int format, int type) {
    Plane fresh = { .width = width, .height = height, .depth = depth, .samples = samples, .format = format };
    freePlane(plane);
    if (!findFormat(format, type, &fresh)) { glFail(gl, GL_INVALID_ENUM); return 0; }
    if (width < 0 || height < 0 || depth < 0 || width > LARGEST_SIDE || height > LARGEST_SIDE || depth > 2048) { glFail(gl, GL_INVALID_VALUE); return 0; }
    double count = (double)width * height * depth * samples, bytes = count * (double)sizeOfStore(fresh.store);
    if (bytes > LARGEST_PLANE) { glFail(gl, GL_OUT_OF_MEMORY); return 0; }
    fresh.data = calloc((size_t)count + 1, sizeOfStore(fresh.store));
    if (fresh.store == StoreDepth && fresh.channels == 2) fresh.stencil = calloc((size_t)count + 1, 1);
    if (!fresh.data || (fresh.store == StoreDepth && fresh.channels == 2 && !fresh.stencil)) { freePlane(&fresh); glFail(gl, GL_OUT_OF_MEMORY); return 0; }
    if (fresh.store == StoreDepth) for (size_t index = 0; index < (size_t)count; index++) fresh.floats[index] = 1;     // nothing is nearer than that
    if (fresh.channels < 4 && fresh.store != StoreDepth) for (size_t index = 0; index < (size_t)count; index++) { // what is not there reads as 1
        if (fresh.store == StoreBytes) fresh.bytes[index] = 0xFF000000; else if (fresh.store == StoreFloats) fresh.floats[index * 4 + 3] = 1; else fresh.wholes[index * 4 + 3] = 1;
    }
    *plane = fresh;
    return 1;
}

float glStraight[256];
uint8_t glCurved[4097];
static void makeCurves(void) {
    if (glCurved[4096]) return;
    for (int index = 0; index < 256; index++) { double value = index / 255.0; glStraight[index] = (float)(value <= 0.04045 ? value / 12.92 : pow((value + 0.055) / 1.055, 2.4)); }
    for (int index = 0; index <= 4096; index++) { double value = index / 4096.0; glCurved[index] = (uint8_t)((value <= 0.0031308 ? value * 12.92 : 1.055 * pow(value, 1 / 2.4) - 0.055) * 255 + 0.5); }
}

void putTexel(Plane *plane, size_t place, const Word color[4]) {
    if (plane->store == StoreBytes) { float four[4] = { color[0].f, color[1].f, color[2].f, color[3].f }; plane->bytes[place] = packed(plane, four); }
    else if (plane->store == StoreDepth) { plane->floats[place] = color[0].f; if (plane->stencil) plane->stencil[place] = (uint8_t)color[1].u; }
    else for (int channel = 0; channel < 4; channel++) plane->wholes[place * 4 + (size_t)channel] = channel < plane->channels ? color[channel].i : channel < 3 ? 0 : plane->store == StoreFloats ? 0x3F800000 : 1;
}

void texelOf(const Plane *plane, int x, int y, int layer, Word color[4]) {
    size_t place = placeIn(plane, x, y, layer);
    if (plane->store == StoreDepth) { color[0].f = plane->floats[place]; color[1].u = plane->stencil ? plane->stencil[place] : 0; color[2].u = 0; color[3].f = 1; return; }
    if (plane->store == StoreWholes) { memcpy(color, plane->wholes + place * 4, 16); return; }
    float sum[4] = { 0 }, one[4];
    for (int sample = 0; sample < plane->samples; sample++) {
        if (plane->store == StoreBytes) unpack(plane, plane->bytes[place + (size_t)sample], one); else memcpy(one, plane->floats + (place + (size_t)sample) * 4, 16);
        for (int channel = 0; channel < 4; channel++) sum[channel] += one[channel];
    }
    for (int channel = 0; channel < 4; channel++) color[channel].f = sum[channel] / (float)plane->samples;
}

// MARK: - Pixels as pages give them

static int channelsOf(int format) {
    switch (format) {
    case GL_RED: case GL_RED_INTEGER: case GL_ALPHA: case GL_LUMINANCE: case GL_DEPTH_COMPONENT: return 1;
    case GL_RG: case GL_RG_INTEGER: case GL_LUMINANCE_ALPHA: case GL_DEPTH_STENCIL: return 2;
    case GL_RGB: case GL_RGB_INTEGER: return 3;
    case GL_RGBA: case GL_RGBA_INTEGER: return 4;
    default: return 0;
    }
}
static size_t bytesOfType(int type) { // negative kinds have all channels in one number
    switch (type) {
    case GL_BYTE: case GL_UNSIGNED_BYTE: return 1;
    case GL_SHORT: case GL_UNSIGNED_SHORT: case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: return 2;
    case GL_INT: case GL_UNSIGNED_INT: case GL_FLOAT: return 4;
    default: return 0;
    }
}
size_t texelSize(int format, int type) {
    int channels = channelsOf(format);
    if (type == GL_UNSIGNED_SHORT_4444 || type == GL_UNSIGNED_SHORT_5551 || type == GL_UNSIGNED_SHORT_565) return 2;
    if (type == GL_UNSIGNED_INT_2101010 || type == GL_UNSIGNED_INT_24_8 || type == GL_UNSIGNED_INT_111110F || type == GL_UNSIGNED_INT_5999) return 4;
    if (type == GL_FLOAT_32_24_8) return 8;
    return (size_t)channels * bytesOfType(type);
}

static float smallFloat(uint32_t bits, int mantissa) { uint32_t half = bits << (10 - mantissa); return halfToFloat(half); }

static void readTexel(const uint8_t *bytes, int format, int type, Word color[4]) {
    int channels = channelsOf(format), isWhole = format == GL_RED_INTEGER || format == GL_RG_INTEGER || format == GL_RGB_INTEGER || format == GL_RGBA_INTEGER;
    uint16_t two = 0;
    uint32_t four = 0;
    size_t size = bytesOfType(type);
    for (int channel = 0; channel < 4; channel++) if (isWhole) color[channel].i = channel == 3; else color[channel].f = channel == 3;
    if (!size) {
        size = texelSize(format, type);
        if (size == 2) memcpy(&two, bytes, 2); else memcpy(&four, bytes, 4);
        switch (type) {
        case GL_UNSIGNED_SHORT_4444: for (int channel = 0; channel < 4; channel++) color[channel].f = (float)(two >> (12 - 4 * channel) & 15) / 15; break;
        case GL_UNSIGNED_SHORT_5551: for (int channel = 0; channel < 3; channel++) color[channel].f = (float)(two >> (11 - 5 * channel) & 31) / 31; color[3].f = (float)(two & 1); break;
        case GL_UNSIGNED_SHORT_565: color[0].f = (float)(two >> 11) / 31; color[1].f = (float)(two >> 5 & 63) / 63; color[2].f = (float)(two & 31) / 31; break;
        case GL_UNSIGNED_INT_2101010: for (int channel = 0; channel < 4; channel++) { uint32_t part = four >> 10 * channel & (channel < 3 ? 1023 : 3); if (isWhole) color[channel].u = part; else color[channel].f = (float)part / (channel < 3 ? 1023 : 3); } break;
        case GL_UNSIGNED_INT_111110F: color[0].f = smallFloat(four & 2047, 6); color[1].f = smallFloat(four >> 11 & 2047, 6); color[2].f = smallFloat(four >> 22, 5); break;
        case GL_UNSIGNED_INT_5999: for (int channel = 0; channel < 3; channel++) color[channel].f = (float)ldexp(four >> 9 * channel & 511, (int)(four >> 27) - 24); break;
        case GL_UNSIGNED_INT_24_8: color[0].f = (float)((four >> 8) / 16777215.0); color[1].u = four & 255; break;
        case GL_FLOAT_32_24_8: memcpy(&color[0], bytes, 4); memcpy(&four, bytes + 4, 4); color[1].u = four & 255; break;
        default: break;
        }
        return;
    }
    Word given[4] = { { 0 } };
    for (int channel = 0; channel < channels; channel++, bytes += size) {
        Word *to = &given[channel];
        if (size == 2) memcpy(&two, bytes, 2);
        if (size == 4) memcpy(&four, bytes, 4);
        switch (type) {
        case GL_UNSIGNED_BYTE: if (isWhole) to->u = *bytes; else to->f = (float)*bytes / 255; break;
        case GL_BYTE: if (isWhole) to->i = (int8_t)*bytes; else to->f = mostOf((float)(int8_t)*bytes / 127, -1); break;
        case GL_UNSIGNED_SHORT: if (isWhole) to->u = two; else to->f = (float)two / 65535; break;
        case GL_SHORT: if (isWhole) to->i = (int16_t)two; else to->f = mostOf((float)(int16_t)two / 32767, -1); break;
        case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: to->f = halfToFloat(two); break;
        case GL_UNSIGNED_INT: if (isWhole) to->u = four; else to->f = (float)(four / 4294967295.0); break;
        default: to->u = four; break;
        }
    }
    if (format == GL_ALPHA) { color[0].f = color[1].f = color[2].f = 0; color[3] = given[0]; }
    else if (format == GL_LUMINANCE || format == GL_LUMINANCE_ALPHA) { color[0] = color[1] = color[2] = given[0]; if (format == GL_LUMINANCE_ALPHA) color[3] = given[1]; }
    else for (int channel = 0; channel < channels; channel++) color[channel] = given[channel];
}

static int isInside(const Plane *plane, int x, int y, int z, int width, int height, int depth) { return x >= 0 && y >= 0 && z >= 0 && width >= 0 && height >= 0 && depth >= 0 && x <= plane->width - width && y <= plane->height - height && z <= plane->depth - depth; }

int readTexels(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int depth, int format, int type, const uint8_t *bytes, size_t length) {
    size_t size = texelSize(format, type), row = (size_t)(gl->unpackRow ? gl->unpackRow : width) * size, align = (size_t)gl->unpackAlignment;
    if (!size) { glFail(gl, GL_INVALID_ENUM); return 0; }
    if (!isInside(plane, x, y, z, width, height, depth)) { glFail(gl, GL_INVALID_VALUE); return 0; }
    if (!width || !height || !depth) return 1;
    row = (row + align - 1) / align * align;
    size_t rows = (size_t)(gl->unpackHeight && gl->isSecond ? gl->unpackHeight : height), start = ((size_t)gl->unpackSkip[2] * rows + (size_t)gl->unpackSkip[1]) * row + (size_t)gl->unpackSkip[0] * size;
    if (start + ((size_t)(depth - 1) * rows + (size_t)(height - 1)) * row + (size_t)width * size > length) { glFail(gl, GL_INVALID_OPERATION); return 0; }
    int isPlain = format == GL_RGBA && type == GL_UNSIGNED_BYTE && plane->store == StoreBytes && plane->channels == 4 && !gl->weakens;
    for (int layer = 0; layer < depth; layer++) for (int line = 0; line < height; line++) {
        const uint8_t *from = bytes + start + ((size_t)layer * rows + (size_t)line) * row;
        size_t place = placeIn(plane, x, y + (gl->flips ? height - 1 - line : line), z + layer);
        for (int column = 0; column < width; column++, from += size, place++) {
            if (isPlain) { plane->bytes[place] = from[0] | (uint32_t)from[1] << 8 | (uint32_t)from[2] << 16 | (uint32_t)from[3] << 24; continue; }
            Word color[4];
            readTexel(from, format, type, color);
            if (gl->weakens && plane->store != StoreWholes && plane->store != StoreDepth) for (int channel = 0; channel < 3; channel++) color[channel].f *= color[3].f;
            if (plane->isCurved) { // the bytes are kept as they are
                plane->bytes[place] = byteOf(color[0].f) | byteOf(color[1].f) << 8 | byteOf(color[2].f) << 16 | (plane->channels < 4 ? 255 : byteOf(color[3].f)) << 24;
            } else putTexel(plane, place, color);
        }
    }
    return 1;
}

void readPicture(Gl *gl, Plane *plane, int x, int y, int z, int width, int height, int format, const uint32_t *pixels, int row) {
    if (!isInside(plane, x, y, z, width, height, 1)) { glFail(gl, GL_INVALID_VALUE); return; }
    if (plane->store == StoreDepth || plane->store == StoreWholes) { glFail(gl, GL_INVALID_OPERATION); return; }
    for (int line = 0; line < height; line++) for (int column = 0; column < width; column++) {
        uint32_t own = pixels[(size_t)line * (size_t)row + (size_t)column], alpha = own >> 24, parts[4] = { own >> 16 & 255, own >> 8 & 255, own & 255, alpha };
        if (!gl->weakens && alpha && alpha < 255) for (int channel = 0; channel < 3; channel++) { parts[channel] = (parts[channel] * 255 + alpha / 2) / alpha; if (parts[channel] > 255) parts[channel] = 255; }
        if (format == GL_ALPHA) parts[0] = parts[1] = parts[2] = 0;
        if (format == GL_LUMINANCE || format == GL_LUMINANCE_ALPHA) parts[1] = parts[2] = parts[0];
        if (format == GL_LUMINANCE || plane->channels < 4) parts[3] = 255;
        for (int channel = plane->channels; channel < 3; channel++) parts[channel] = 0;
        size_t place = placeIn(plane, x + column, y + (gl->flips ? height - 1 - line : line), z);
        if (plane->store == StoreBytes) plane->bytes[place] = parts[0] | parts[1] << 8 | parts[2] << 16 | parts[3] << 24;
        else for (int channel = 0; channel < 4; channel++) plane->floats[place * 4 + (size_t)channel] = (float)parts[channel] / 255;
    }
}

// What is seen goes back to the page.
int writeTexels(Gl *gl, int x, int y, int width, int height, int format, int type, uint8_t *bytes, size_t length) {
    Plane *plane;
    int layer, channels = channelsOf(format);
    size_t size = texelSize(format, type), own = bytesOfType(type), align = (size_t)gl->packAlignment, row = ((size_t)(gl->packRow ? gl->packRow : width) * size + align - 1) / align * align, start = (size_t)gl->packSkip[1] * row + (size_t)gl->packSkip[0] * size;
    if (!readPlane(gl, &plane, &layer)) { glFail(gl, GL_INVALID_FRAMEBUFFER_OPERATION); return 0; }
    useHere(plane, 0);
    if (width < 0 || height < 0) { glFail(gl, GL_INVALID_VALUE); return 0; }
    if (!size || (!own && type != GL_UNSIGNED_INT_24_8)) { glFail(gl, GL_INVALID_ENUM); return 0; }
    if (!width || !height) return 1;
    if (start + (size_t)(height - 1) * row + (size_t)width * size > length || !own) { glFail(gl, GL_INVALID_OPERATION); return 0; }
    for (int line = 0; line < height; line++) for (int column = 0; column < width; column++) {
        uint8_t *to = bytes + start + (size_t)line * row + (size_t)column * size;
        if (x + column < 0 || y + line < 0 || x + column >= plane->width || y + line >= plane->height) continue;
        Word color[4];
        texelOf(plane, x + column, y + line, layer, color);
        if (plane->isCurved) for (int channel = 0; channel < 3; channel++) color[channel].f = (float)curvedByte(color[channel].f) / 255;
        if (format == GL_ALPHA) color[0] = color[3];
        for (int channel = 0; channel < channels; channel++, to += own) {
            Word one = color[channel];
            uint16_t two;
            if (plane->store == StoreWholes) { if (own == 1) *to = (uint8_t)one.u; else if (own == 2) { two = (uint16_t)one.u; memcpy(to, &two, 2); } else memcpy(to, &one, 4); continue; }
            switch (type) {
            case GL_UNSIGNED_BYTE: *to = (uint8_t)byteOf(one.f); break;
            case GL_BYTE: *to = (uint8_t)(int8_t)(mostOf(-1, leastOf(1, one.f)) * 127); break;
            case GL_HALF_FLOAT: case GL_HALF_FLOAT_OES: two = (uint16_t)floatToHalf(one.f); memcpy(to, &two, 2); break;
            case GL_UNSIGNED_SHORT: two = (uint16_t)(mostOf(0, leastOf(1, one.f)) * 65535 + 0.5f); memcpy(to, &two, 2); break;
            default: memcpy(to, &one, 4); break;
            }
        }
    }
    return 1;
}

void makeLevels(Gl *gl, GlTexture *texture) {
    int faces = texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1, base = texture->looking.base < LEVELS ? texture->looking.base : LEVELS - 1, end = base + 1;
    for (int face = 0; face < faces; face++) {
        const Plane *above = &texture->levels[face][base];
        if (!above->data || above->store == StoreDepth || above->store == StoreWholes || packedExtension(above->format)) { glFail(gl, GL_INVALID_OPERATION); return; }
        for (int level = base + 1; level < LEVELS && (above->width > 1 || above->height > 1 || (texture->target == GL_TEXTURE_3D && above->depth > 1)); level++) {
            Plane *plane = &texture->levels[face][level];
            int width = above->width > 1 ? above->width / 2 : 1, height = above->height > 1 ? above->height / 2 : 1, depth = texture->target == GL_TEXTURE_3D && above->depth > 1 ? above->depth / 2 : above->depth;
            if (plane->width != width || plane->height != height || plane->depth != depth || plane->format != above->format || plane->store != above->store) if (!makePlane(gl, plane, width, height, depth, 1, above->format, above->store == StoreFloats ? GL_FLOAT : GL_UNSIGNED_BYTE)) return;
            above = plane;
            end = level + 1;
        }
    }
    if (levelsOnCard(gl, texture, base, end)) return;
    useTextureHere(texture, 1);
    for (int face = 0; face < faces; face++) {
        const Plane *above = &texture->levels[face][base];
        for (int level = base + 1; level < end; level++) {
            Plane *plane = &texture->levels[face][level];
            int width = plane->width, height = plane->height, depth = plane->depth, isDeep = depth != above->depth;
            for (int layer = 0; layer < depth; layer++) for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) {
                Word sum[4] = { { 0 } }, one[4];
                int count = isDeep ? 8 : 4;
                for (int corner = 0; corner < count; corner++) {
                    int fromX = x * 2 + (corner & 1), fromY = y * 2 + (corner >> 1 & 1);
                    texelOf(above, fromX < above->width ? fromX : above->width - 1, fromY < above->height ? fromY : above->height - 1, isDeep ? layer * 2 + (corner >> 2) : layer, one);
                    for (int channel = 0; channel < 4; channel++) sum[channel].f += one[channel].f / (float)count;
                }
                putTexel(plane, placeIn(plane, x, y, layer), sum);
            }
            above = plane;
        }
    }
}

// MARK: - Where it is drawn

static int planeOf(const Attachment *attachment, Plane **plane, int *layer) {
    if (attachment->buffer) { *plane = &attachment->buffer->plane; *layer = 0; return attachment->buffer->plane.data != NULL; }
    if (!attachment->texture || attachment->level < 0 || attachment->level >= LEVELS) return 0;
    *plane = &attachment->texture->levels[attachment->face][attachment->level];
    *layer = attachment->layer;
    return (*plane)->data != NULL && *layer < (*plane)->depth;
}

int isComplete(const GlFramebuffer *framebuffer) {
    int width = -1, height = -1, count = 0;
    Plane *plane;
    int layer;
    if (!framebuffer) return 1;
    for (int index = 0; index < COLORS + 2; index++) {
        const Attachment *one = index < COLORS ? &framebuffer->colors[index] : index == COLORS ? &framebuffer->depth : &framebuffer->stencil;
        if (!one->texture && !one->buffer) continue;
        if (!planeOf(one, &plane, &layer) || packedExtension(plane->format) || (plane->store == StoreDepth) != (index >= COLORS) || !plane->width || !plane->height) return 0;
        if (width >= 0 && (plane->width != width || plane->height != height)) return 0;
        width = plane->width; height = plane->height;
        count++;
    }
    return count > 0;
}

int drawnPlane(Gl *gl, int which, Plane **plane, int *layer) {
    if (!gl->drawn) {
        *layer = 0;
        *plane = which < 0 ? &gl->depth : &gl->color;
        return which < 0 ? gl->depth.data != NULL && (which == -1 ? gl->hasDepth : gl->hasStencil && gl->depth.stencil != NULL) : which == 0 && gl->ownDraw && gl->color.data != NULL;
    }
    if (which == -1) return planeOf(&gl->drawn->depth, plane, layer);
    if (which == -2) return planeOf(&gl->drawn->stencil, plane, layer) && (*plane)->stencil;
    return which < COLORS && gl->drawn->draws[which] >= 0 && planeOf(&gl->drawn->colors[gl->drawn->draws[which]], plane, layer);
}
// Nobody wants what is there any more: a GPU then need not write it to memory. All of it, and of the canvas only its depths.
void invalidateGl(Gl *gl, int target, int attachment) {
    const GlFramebuffer *framebuffer = target == GL_READ_FRAMEBUFFER ? gl->read : gl->drawn;
    Plane *plane = NULL;
    int layer = 0, isDepth = attachment == GL_DEPTH_ATTACHMENT || attachment == 0x821A || (!framebuffer && attachment == 0x1801);
    if (!framebuffer) { if (isDepth && gl->depth.data && !gl->depth.stencil) leaveOnCard(gl, &gl->depth, 0); return; }
    if (attachment >= GL_COLOR_ATTACHMENT0 && attachment < GL_COLOR_ATTACHMENT0 + COLORS) { if (!planeOf(&framebuffer->colors[attachment - GL_COLOR_ATTACHMENT0], &plane, &layer)) return; }
    else if (!isDepth || !planeOf(&framebuffer->depth, &plane, &layer) || (plane->stencil && attachment != 0x821A)) return;
    leaveOnCard(gl, plane, layer);
}

int readPlane(Gl *gl, Plane **plane, int *layer) {
    if (!gl->read) { *plane = &gl->color; *layer = 0; return gl->ownRead && gl->color.data != NULL; }
    if (gl->read->reads < 0) return 0;
    return planeOf(&gl->read->colors[gl->read->reads], plane, layer);
}

void emptyShown(Gl *gl) { // what was shown is gone, unless the page wants it kept
    if (!gl->isShown || gl->drawn) return;
    gl->isShown = 0;
    if (gl->isKept || !gl->color.data) return;
    if (hasCard() && gl->ownDraw) { // as a page would, all of it
        static const Word nothing[4];
        int cuts = gl->cuts, mask = gl->colorMask, writes = gl->writesDepth, stencils = gl->stencil[0].writes, isDone;
        gl->cuts = 0; gl->colorMask = 15; gl->writesDepth = 1; gl->stencil[0].writes = 255;
        isDone = clearOnCard(gl, 0, nothing, 0, 0, 1) && (!gl->depth.data || (clearOnCard(gl, 0, NULL, 1, 0, 2) && (!gl->depth.stencil || clearOnCard(gl, 0, NULL, 0, 0, 4))));
        gl->cuts = cuts; gl->colorMask = mask; gl->writesDepth = writes; gl->stencil[0].writes = stencils;
        if (isDone) return;
    }
    useHere(&gl->color, 1);
    useHere(&gl->depth, 1);
    size_t count = (size_t)gl->color.width * (size_t)gl->color.height * (size_t)gl->color.samples;
    memset(gl->color.bytes, 0, count * 4);
    if (gl->depth.data) for (size_t index = 0; index < count; index++) gl->depth.floats[index] = 1;
    if (gl->depth.stencil) memset(gl->depth.stencil, 0, count);
}

void limitTo(int area[4], const int part[4]) {
    if (part[0] > area[0]) area[0] = part[0];
    if (part[1] > area[1]) area[1] = part[1];
    if ((int64_t)part[0] + part[2] < area[2]) area[2] = part[0] + part[2];
    if ((int64_t)part[1] + part[3] < area[3]) area[3] = part[1] + part[3];
}

uint32_t bytesOfMask(int mask) { uint32_t bytes = 0; for (int channel = 0; channel < 4; channel++) if (mask >> channel & 1) bytes |= 255u << 8 * channel; return bytes; }

// what: 1 a color, 2 the depth, 4 the stencil
void clearOne(Gl *gl, int which, const Word color[4], float depth, int stencil, int what) {
    Plane *plane;
    int layer;
    emptyShown(gl);
    if (!drawnPlane(gl, what & 1 ? which : what & 2 ? -1 : -2, &plane, &layer)) return;
    if (!gl->drawn) gl->isChanged = 1;
    if (clearOnCard(gl, which, color, depth, stencil, what)) return;
    useHere(plane, 1);
    int area[4] = { 0, 0, plane->width, plane->height };
    if (gl->cuts) limitTo(area, gl->scissor);
    float four[4] = { 0 };
    if (color) for (int channel = 0; channel < 4; channel++) four[channel] = color[channel].f;
    uint32_t bytes = plane->store == StoreBytes ? packed(plane, four) : 0, mask = bytesOfMask(gl->colorMask);
    int writes = gl->stencil[0].writes & 255;
    for (int y = area[1]; y < area[3]; y++) {
        size_t from = placeIn(plane, area[0], y, layer), to = area[2] > area[0] ? from + (size_t)(area[2] - area[0]) * (size_t)plane->samples : from;
        if (what & 6) {
            if (what & 2 && gl->writesDepth) for (size_t place = from; place < to; place++) plane->floats[place] = depth;
            if (what & 4 && plane->stencil) for (size_t place = from; place < to; place++) plane->stencil[place] = (uint8_t)((plane->stencil[place] & ~writes) | (stencil & writes));
        } else if (plane->store == StoreBytes) {
            if (mask == 0xFFFFFFFF) for (size_t place = from; place < to; place++) plane->bytes[place] = bytes;
            else for (size_t place = from; place < to; place++) plane->bytes[place] = (plane->bytes[place] & ~mask) | (bytes & mask);
        } else for (size_t place = from; place < to; place++) for (int channel = 0; channel < plane->channels; channel++) if (gl->colorMask >> channel & 1) plane->wholes[place * 4 + (size_t)channel] = color[channel].i;
    }
}

void clearGl(Gl *gl, int bits) {
    Word color[4];
    if (bits & ~(GL_COLOR_BIT | GL_DEPTH_BIT | GL_STENCIL_BIT)) { glFail(gl, GL_INVALID_VALUE); return; }
    if (!isComplete(gl->drawn)) { glFail(gl, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    for (int channel = 0; channel < 4; channel++) color[channel].f = gl->clearColor[channel];
    if (bits & GL_COLOR_BIT) for (int which = 0; which < COLORS; which++) clearOne(gl, which, color, 0, 0, 1);
    if (bits & GL_DEPTH_BIT) clearOne(gl, 0, NULL, gl->clearDepth, 0, 2);
    if (bits & GL_STENCIL_BIT) clearOne(gl, 0, NULL, 0, gl->clearStencil, 4);
}

void copyPart(Gl *gl, Plane *to, int toLayer, int x, int y, const Plane *from, int fromLayer, int fromX, int fromY, int width, int height) {
    if (width < 0 || height < 0 || !isInside(to, x, y, toLayer, width, height, 1)) { glFail(gl, GL_INVALID_VALUE); return; }
    if ((to->store == StoreDepth) != (from->store == StoreDepth) || (to->store == StoreWholes) != (from->store == StoreWholes)) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (copyOnCard(gl, to, toLayer, (Plane *)from, fromLayer, (int[]){ x, y, x + width, y + height }, (double[]){ fromX - x, fromY - y }, (double[]){ 1, 1 }, 0)) return;
    useHere((Plane *)from, 0);
    useHere(to, 1);
    for (int row = 0; row < height; row++) for (int column = 0; column < width; column++) {
        Word color[4];
        if (fromX + column < 0 || fromY + row < 0 || fromX + column >= from->width || fromY + row >= from->height) continue;
        texelOf(from, fromX + column, fromY + row, fromLayer, color);
        putTexel(to, placeIn(to, x + column, y + row, toLayer), color);
    }
}

static void blitPlane(Gl *gl, Plane *to, int toLayer, const Plane *from, int fromLayer, const int source[4], const int aim[4], int isSmooth, int what) {
    int area[4] = { 0, 0, to->width, to->height }, left = aim[0] < aim[2] ? aim[0] : aim[2], right = aim[0] < aim[2] ? aim[2] : aim[0], bottom = aim[1] < aim[3] ? aim[1] : aim[3], top = aim[1] < aim[3] ? aim[3] : aim[1];
    if (left == right || bottom == top) return;
    limitTo(area, (int[]){ left, bottom, right - left, top - bottom });
    if (gl->cuts) limitTo(area, gl->scissor);
    double across = (double)(source[2] - source[0]) / (aim[2] - aim[0]), down = (double)(source[3] - source[1]) / (aim[3] - aim[1]);
    if (fabs(across) == 1 && fabs(down) == 1) isSmooth = 0;
    if (!(what & 4) && copyOnCard(gl, to, toLayer, (Plane *)from, fromLayer, area, (double[]){ source[0] - aim[0] * across, source[1] - aim[1] * down }, (double[]){ across, down }, isSmooth)) return;
    useHere((Plane *)from, 0);
    useHere(to, 1);
    for (int y = area[1]; y < area[3]; y++) for (int x = area[0]; x < area[2]; x++) {
        double fromX = source[0] + (x + 0.5 - aim[0]) * across, fromY = source[1] + (y + 0.5 - aim[1]) * down;
        Word color[4] = { { 0 } }, one[4];
        if (fromX < 0 || fromY < 0 || fromX >= from->width || fromY >= from->height) continue;
        if (isSmooth && from->store != StoreWholes && from->store != StoreDepth) {
            double px = floor(fromX - 0.5), py = floor(fromY - 0.5), partX = fromX - 0.5 - px, partY = fromY - 0.5 - py;
            for (int corner = 0; corner < 4; corner++) {
                int ownX = (int)px + (corner & 1), ownY = (int)py + (corner >> 1);
                double share = (corner & 1 ? partX : 1 - partX) * (corner >> 1 ? partY : 1 - partY);
                texelOf(from, ownX < 0 ? 0 : ownX >= from->width ? from->width - 1 : ownX, ownY < 0 ? 0 : ownY >= from->height ? from->height - 1 : ownY, fromLayer, one);
                for (int channel = 0; channel < 4; channel++) color[channel].f += (float)share * one[channel].f;
            }
        } else texelOf(from, (int)fromX, (int)fromY, fromLayer, color);
        size_t place = placeIn(to, x, y, toLayer);
        for (int sample = 0; sample < to->samples; sample++) {
            if (what & 1) putTexel(to, place + (size_t)sample, color);
            if (what & 2) to->floats[place + (size_t)sample] = color[0].f;
            if (what & 4 && to->stencil) to->stencil[place + (size_t)sample] = (uint8_t)color[1].u;
        }
    }
}

void blitGl(Gl *gl, const int from[4], const int to[4], int bits, int isSmooth) {
    Plane *source, *aim;
    int fromLayer, toLayer;
    if (!isComplete(gl->drawn) || !isComplete(gl->read)) { glFail(gl, GL_INVALID_FRAMEBUFFER_OPERATION); return; }
    emptyShown(gl);
    if (!gl->drawn) gl->isChanged = 1;
    if (bits & GL_COLOR_BIT && readPlane(gl, &source, &fromLayer)) for (int which = 0; which < COLORS; which++) if (drawnPlane(gl, which, &aim, &toLayer)) { if (source->data == aim->data) { glFail(gl, GL_INVALID_OPERATION); return; } blitPlane(gl, aim, toLayer, source, fromLayer, from, to, isSmooth, 1); }
    int what = (bits & GL_DEPTH_BIT ? 2 : 0) | (bits & GL_STENCIL_BIT ? 4 : 0);
    int hasSource = gl->read ? planeOf(gl->read->depth.texture || gl->read->depth.buffer ? &gl->read->depth : &gl->read->stencil, &source, &fromLayer) : (source = &gl->depth, fromLayer = 0, gl->depth.data != NULL);
    if (what && hasSource && drawnPlane(gl, what & 2 ? -1 : -2, &aim, &toLayer) && source->data != aim->data) blitPlane(gl, aim, toLayer, source, fromLayer, from, to, 0, what);
}

// MARK: - The canvas

void *addThing(Gl *gl, enum ThingKind kind, size_t size) {
    Thing *thing = calloc(1, size);
    if (!thing) { glFail(gl, GL_OUT_OF_MEMORY); return NULL; }
    thing->kind = kind;
    thing->next = gl->things;
    return gl->things = thing;
}

void sizeGl(Gl *gl) {
    const Bitmap *bitmap = &gl->canvas->image->bitmap;
    makePlane(gl, &gl->color, bitmap->width, bitmap->height, 1, gl->isSmooth ? 4 : 1, 0x8058, 0);
    freePlane(&gl->depth);
    if (gl->hasDepth || gl->hasStencil) makePlane(gl, &gl->depth, bitmap->width, bitmap->height, 1, gl->isSmooth ? 4 : 1, gl->hasStencil ? 0x88F0 : 0x81A6, 0);
    gl->isShown = 1;
    int isKept = gl->isKept;
    gl->isKept = 0;
    GlFramebuffer *drawn = gl->drawn;
    gl->drawn = NULL;
    emptyShown(gl);
    gl->drawn = drawn;
    gl->isKept = isKept;
    gl->isChanged = 1;
}

Gl *makeGl(Document *document, Node *canvas, int isSecond) {
    Gl *gl = calloc(1, sizeof *gl);
    if (!gl) return NULL;
    makeCurves();
    *gl = (Gl){ .document = document, .canvas = canvas, .isSecond = isSecond, .breaks = isSecond, .hasAlpha = 1, .hasDepth = 1, .isSmooth = 1, .isWeakened = 1, .ownDraw = 1, .ownRead = 1, .culled = GL_BACK, .front = GL_CCW, .depthFunction = GL_LESS, .writesDepth = 1, .colorMask = 15,
                .depthRange = { 0, 1 }, .clearDepth = 1, .lineWidth = 1, .blendEquation = { GL_FUNC_ADD, GL_FUNC_ADD }, .blendFrom = { 1, 1 }, .unpackAlignment = 4, .packAlignment = 4 };
    for (int side = 0; side < 2; side++) gl->stencil[side] = (Stencil){ GL_ALWAYS, 0, -1, -1, GL_KEEP, GL_KEEP, GL_KEEP };
    for (int index = 0; index < ATTRIBUTES; index++) gl->fixed[index][3].f = 1;
    gl->arrays = gl->ownArrays = addThing(gl, ThingArrays, sizeof(GlArrays));
    for (int index = 0; index < ATTRIBUTES; index++) { gl->ownArrays->arrays[index].size = 4; gl->ownArrays->arrays[index].type = GL_FLOAT; }
    for (int index = 0; index < ATTRIBUTES; index++) gl->fixedKinds[index] = KindFloat;
    gl->transform = gl->ownTransform = addThing(gl, ThingTransform, sizeof(GlTransform));
    gl->viewport[2] = gl->scissor[2] = canvas->image->bitmap.width;
    gl->viewport[3] = gl->scissor[3] = canvas->image->bitmap.height;
    return gl;
}

void forgetProgram(GlProgram *program) {
    forgetProgramOnCard(program);
    for (int side = 0; side < 2; side++) {
        freeShader(program->shaders[side]);
        free(program->uniforms[side]);
        free(program->same[side]);
        free(program->memory[side]);
        program->shaders[side] = NULL; program->uniforms[side] = program->same[side] = NULL; program->memory[side] = NULL;
    }
    free(program->inputs); free(program->uniformList); free(program->blocks); free(program->sources); free(program->isFlat); free(program->captures);
    program->inputs = NULL; program->uniformList = NULL; program->blocks = NULL; program->captures = NULL; program->sources = program->isFlat = NULL;
    program->inputCount = program->uniformCount = program->blockCount = program->captureCount = program->isLinked = 0;
}

void freeGl(Gl *gl) {
    if (!gl) return;
    for (Thing *thing = gl->things, *next; thing; thing = next) {
        next = thing->next;
        switch (thing->kind) {
        case ThingQuery: forgetCountOnCard((GlQuery *)thing); break;
        case ThingBuffer: forgetOnCard(((GlBuffer *)thing)->card, 1); free(((GlBuffer *)thing)->bytes); break;
        case ThingTexture: forgetOnCard(((GlTexture *)thing)->card, 0); for (int face = 0; face < 6; face++) for (int level = 0; level < LEVELS; level++) freePlane(&((GlTexture *)thing)->levels[face][level]); break;
        case ThingRenderbuffer: freePlane(&((GlRenderbuffer *)thing)->plane); break;
        case ThingShader: free(((GlShader *)thing)->source); freeShader(((GlShader *)thing)->shader); break;
        case ThingProgram: forgetProgram((GlProgram *)thing); emptyPool(&((GlProgram *)thing)->pool); break;
        default: break;
        }
        free(thing);
    }
    freePlane(&gl->color);
    freePlane(&gl->depth);
    free(gl);
}

void showGl(Gl *gl) {
    Bitmap *bitmap = &gl->canvas->image->bitmap;
    const Plane *plane = &gl->color;
    if (!gl->isChanged || !bitmap->pixels || !plane->data || plane->width != bitmap->width || plane->height != bitmap->height) return;
    gl->isChanged = 0;
    gl->isShown = 1;
    if (showOnCard(gl, bitmap->pixels, bitmap->width, bitmap->height)) return;
    useHere(&gl->color, 0);
    for (int y = 0; y < plane->height; y++) {
        const uint32_t *from = plane->bytes + placeIn(plane, 0, plane->height - 1 - y, 0);
        uint32_t *to = bitmap->pixels + (size_t)y * (size_t)plane->width;
        for (int x = 0; x < plane->width; x++, from += plane->samples) {
            uint32_t own = from[0];
            if (plane->samples == 4 && (((own ^ from[1]) | (own ^ from[2]) | (own ^ from[3])) != 0)) { // two channels at a time
                uint32_t even = 0x00020002, odd = 0x00020002;
                for (int sample = 0; sample < 4; sample++) { even += from[sample] & 0x00FF00FF; odd += from[sample] >> 8 & 0x00FF00FF; }
                own = (even >> 2 & 0x00FF00FF) | (odd >> 2 & 0x00FF00FF) << 8;
            }
            uint32_t alpha = gl->hasAlpha ? own >> 24 : 255, red = own & 255, green = own >> 8 & 255, blue = own >> 16 & 255;
            if (alpha < 255) {
                if (!gl->isWeakened) { red = (red * alpha + 127) / 255; green = (green * alpha + 127) / 255; blue = (blue * alpha + 127) / 255; }
                if (red > alpha) red = alpha;       // it would be brighter than it can be
                if (green > alpha) green = alpha;
                if (blue > alpha) blue = alpha;
            }
            to[x] = alpha << 24 | red << 16 | green << 8 | blue;
        }
    }
}

// MARK: - Programs

static int typeOfField(const ShaderField *field) { // as WebGL numbers them
    static const int vectors[4][4] = { { GL_FLOAT, 0x8B50, 0x8B51, 0x8B52 }, { GL_INT, 0x8B53, 0x8B54, 0x8B55 }, { GL_UNSIGNED_INT, 0x8DC6, 0x8DC7, 0x8DC8 }, { 0x8B56, 0x8B57, 0x8B58, 0x8B59 } };
    static const int matrices[3][3] = { { 0x8B5A, 0x8B65, 0x8B66 }, { 0x8B67, 0x8B5B, 0x8B68 }, { 0x8B69, 0x8B6A, 0x8B5C } };     // columns, rows
    static const int samplers[3][4] = { { 0x8B5E, 0x8B60, 0x8B5F, 0x8DC1 }, { 0x8DCA, 0x8DCC, 0x8DCB, 0x8DCF }, { 0x8DD2, 0x8DD4, 0x8DD3, 0x8DD7 } };
    static const int images[4] = { 0x904D, 0x9050, 0x904E, 0x9053 };
    if (field->kind == KindSampler && field->image) return images[field->shape] + 11 * (int)field->holds;
    if (field->kind == KindSampler) return field->isShadow ? field->shape == SamplerFlat ? 0x8B62 : field->shape == SamplerCube ? 0x8DC5 : 0x8DC4 : samplers[field->holds][field->shape];
    if (field->columns > 1) return matrices[field->columns - 2][field->rows - 2];
    return vectors[field->kind == KindFloat ? 0 : field->kind == KindWhole ? 1 : field->kind == KindUnsigned ? 2 : 3][field->rows - 1];
}

static void linkProblem(GlProgram *program, const char *text, const char *name) {
    char all[400];
    size_t length = strlen(text), more = strlen(name);
    if (more > 200) more = 200;
    memcpy(all, text, length); memcpy(all + length, name, more);
    program->problem = copyToPool(&program->pool, all, length + more);
}

// Finds what is to go into buffers. 0: there is a problem.
static int findCaptures(GlProgram *program) {
    int all = 0;
    program->isApart = program->wantsApart;
    program->captures = calloc((size_t)program->wantedCount + 1, sizeof *program->captures);
    if (!program->captures) { linkProblem(program, "There is not enough memory", ""); return 0; }
    for (int index = 0; index < program->wantedCount; index++) {
        const char *name = program->wanted[index];
        GlCapture *capture = &program->captures[index];
        for (int other = 0; other < index; other++) if (strcmp(program->wanted[other], name) == 0) { linkProblem(program, "A transform feedback varying is given twice: ", name); return 0; }
        if (strcmp(name, "gl_Position") == 0) *capture = (GlCapture){ name, 0x8B52, 1, 4, SLOT_PLACE };
        else if (strcmp(name, "gl_PointSize") == 0) *capture = (GlCapture){ name, GL_FLOAT, 1, 1, SLOT_SIZE };
        else {
            const ShaderField *field = program->shaders[0]->outputs;
            while (field && strcmp(field->name, name) != 0) field = field->next;
            if (!field) { linkProblem(program, "The vertex shader does not declare the transform feedback varying ", name); return 0; }
            *capture = (GlCapture){ name, typeOfField(field), field->count, field->rows * field->columns * field->count, field->slot };
        }
        all += capture->words;
        if (all > CAPTURED_WORDS || (program->isApart && (index >= CAPTURES || capture->words > 4))) { linkProblem(program, "Too much transform feedback, from ", name); return 0; }
        program->captureCount++;
    }
    return 1;
}

static int isSameBlock(const GlProgram *program, const GlBlock *block) { // in both shaders
    const ShaderField *fields[2] = { program->shaders[0]->uniforms, program->shaders[1]->uniforms };
    for (;;) {
        for (int side = 0; side < 2; side++) while (fields[side] && fields[side]->block != block->numbers[side]) fields[side] = fields[side]->next;
        const ShaderField *one = fields[0], *other = fields[1];
        if (!one || !other) return one == other;
        if (strcmp(one->name, other->name) != 0 || typeOfField(one) != typeOfField(other) || one->count != other->count || one->isArray != other->isArray || one->isTurned != other->isTurned || one->offset != other->offset) return 0;
        fields[0] = one->next; fields[1] = other->next;
    }
}

void linkGl(Gl *gl, GlProgram *program) {
    forgetProgram(program);
    program->problem = NULL;
    int isCompute = program->attached[0] && program->attached[0]->type == GL_COMPUTE_SHADER;
    if (isCompute && program->attached[1]) { linkProblem(program, "A compute shader has to be alone", ""); return; }
    for (int side = 0; side < 2; side++) {
        GlShader *shader = program->attached[side];
        if (side && isCompute) { program->shaders[1] = calloc(1, sizeof(Shader)); if (!program->shaders[1]) { glFail(gl, GL_OUT_OF_MEMORY); return; } continue; }
        if (!shader || !shader->shader || shader->shader->problem) { linkProblem(program, "A shader is missing or was not compiled", ""); return; }
        // The first program that wants it gets what was read; another one has it read again.
        if (shader->isKept) { program->shaders[side] = readShader(shader->source, shader->type == GL_COMPUTE_SHADER ? ComputeShader : side ? PixelShader : CornerShader, gl->isDesktop ? 3 : gl->isSecond + gl->isLatest); if (!program->shaders[side]) { glFail(gl, GL_OUT_OF_MEMORY); return; } }
        else { program->shaders[side] = shader->shader; shader->shader = calloc(1, sizeof(Shader)); if (!shader->shader) { glFail(gl, GL_OUT_OF_MEMORY); return; } shader->isKept = 1; }
    }
    Shader *corner = program->shaders[0], *pixel = program->shaders[1];
    if (corner->isModern != pixel->isModern && !isCompute) { linkProblem(program, "Versions of the shaders do not match", ""); return; }
    program->sources = malloc((size_t)(pixel->inputWords + 1) * sizeof(int));
    program->isFlat = calloc((size_t)pixel->inputWords + 1, sizeof(int));
    if (!program->sources || !program->isFlat) { glFail(gl, GL_OUT_OF_MEMORY); return; }
    for (const ShaderField *field = pixel->inputs; field; field = field->next) {
        const ShaderField *from = corner->outputs;
        int size = field->rows * field->columns * field->count;
        while (from && strcmp(from->name, field->name) != 0) from = from->next;
        if (!from && field->isUsed) { linkProblem(program, "The vertex shader does not declare the varying ", field->name); return; }
        if (from && (from->kind != field->kind || from->rows != field->rows || from->columns != field->columns || (from->count != field->count && !(strcmp(field->name, "gl_TexCoord") == 0 && field->count < from->count)))) { linkProblem(program, "Types of a varying do not match: ", field->name); return; }
        for (int index = 0; index < size; index++) { program->sources[field->slot + index] = from ? from->slot + index : -1; program->isFlat[field->slot + index] = field->isFlat || field->kind != KindFloat; }
    }
    if (!findCaptures(program)) return;
    // Attributes: first those whose place is said.
    int taken = 0;
    for (int isLater = 0; isLater < 2; isLater++) for (const ShaderField *field = corner->inputs; field; field = field->next) {
        int location = field->location;
        if (!field->isUsed) continue;
        for (const Binding *binding = program->bindings; binding && location < 0; binding = binding->next) if (strcmp(binding->name, field->name) == 0) location = binding->location;
        if ((location < 0) != isLater) continue;
        int mask = (1 << field->columns) - 1;
        if (location < 0) for (location = 0; location < ATTRIBUTES && (taken & mask << location); location++) {}
        if (location + field->columns > ATTRIBUTES) { linkProblem(program, "Too many attributes", ""); return; }
        taken |= mask << location;
        program->inputs = growList(program->inputs, program->inputCount, sizeof *program->inputs);
        program->inputs[program->inputCount++] = (GlInput){ field->name, location, typeOfField(field), field->columns, field->slot };
    }
    for (int side = 0; side < 2; side++) {
        int number = 0;
        for (const ShaderBlock *block = program->shaders[side]->blocks; block; block = block->next, number++) {
            int index = 0;
            while (index < program->blockCount && strcmp(program->blocks[index].name, block->name) != 0) index++;
            if (index == program->blockCount) { program->blocks = growList(program->blocks, program->blockCount, sizeof *program->blocks); program->blocks[program->blockCount++] = (GlBlock){ block->name, block->size, block->binding < UNIFORM_BINDINGS ? block->binding : 0, { -1, -1 }, { -1, -1 }, { 0, 0 } }; }
            program->blocks[index].numbers[side] = number;
            program->blocks[index].firsts[side] = block->first;
            program->blocks[index].isUsed[side] = block->isUsed;
            if (side && program->blocks[index].numbers[0] >= 0 && !isSameBlock(program, &program->blocks[index])) { linkProblem(program, "The shaders do not have the same in the uniform block ", block->name); return; }
        }
        for (const ShaderField *field = program->shaders[side]->uniforms; field; field = field->next) {
            int index = 0;
            if (field->isAgain || (!field->isUsed && field->block < 0)) continue;       // of a block all are there
            while (index < program->uniformCount && strcmp(program->uniformList[index].name, field->name) != 0) index++;
            if (index == program->uniformCount) { program->uniformList = growList(program->uniformList, program->uniformCount, sizeof *program->uniformList); program->uniformList[program->uniformCount++] = (GlUniform){ field->name, typeOfField(field), field->count, field->rows * field->columns, field->location, { NULL, NULL } }; }
            GlUniform *uniform = &program->uniformList[index];
            if (uniform->type != typeOfField(field) || uniform->count != field->count) { linkProblem(program, "Types of a uniform do not match: ", field->name); return; }
            uniform->fields[side] = field;
        }
        const Shader *shader = program->shaders[side];
        size_t bytes = (size_t)shader->registerCount * sizeof(Word[LANES]);
        program->uniforms[side] = calloc((size_t)shader->uniformWords + 1, sizeof(Word));
        for (const ShaderStart *start = shader->starts; start && program->uniforms[side]; start = start->next) memcpy(program->uniforms[side] + start->slot, start->words, (size_t)start->count * sizeof(Word));
        program->stateSeen = 0;
        for (const ShaderField *field = shader->uniforms; field && program->uniforms[side]; field = field->next) if (field->kind == KindSampler && field->binding >= 0) for (int one = 0; one < field->count; one++) program->uniforms[side][field->slot + one].i = field->binding + one;
        program->same[side] = calloc((size_t)shader->sameCount + 1, sizeof(Word));
        program->memory[side] = calloc(1, bytes + 64);
        if (!program->uniforms[side] || !program->same[side] || !program->memory[side]) { glFail(gl, GL_OUT_OF_MEMORY); return; }
        program->registers[side] = (Word (*)[LANES])(void *)(((uintptr_t)program->memory[side] + 63) & ~(uintptr_t)63);
    }
    program->isLinked = 1;
}

// MARK: - What scripts (GlScript.c) and programs (../Space) both ask for

int *switchFor(Gl *gl, int what) {
    switch (what) {
    case GL_CULL_FACE: return &gl->culls;
    case GL_DEPTH_TEST: return &gl->tests;
    case GL_STENCIL_TEST: return &gl->stencils;
    case GL_BLEND: return &gl->blends;
    case GL_SCISSOR_TEST: return &gl->cuts;
    case GL_POLYGON_OFFSET_FILL: return &gl->offsets;
    case GL_RASTERIZER_DISCARD: return &gl->isDropped;
    case GL_SAMPLE_ALPHA_TO_COVERAGE: return &gl->fadesByAlpha;
    default: return NULL;
    }
}

GlBuffer **bufferFor(Gl *gl, int target) {
    switch (target) {
    case GL_ARRAY_BUFFER: return &gl->arrayBuffer;
    case GL_ELEMENT_ARRAY_BUFFER: return &gl->arrays->elements;
    case GL_PIXEL_PACK_BUFFER: return &gl->packBuffer;
    case GL_PIXEL_UNPACK_BUFFER: return &gl->unpackBuffer;
    case GL_UNIFORM_BUFFER: return &gl->uniformBuffer;
    case GL_COPY_READ_BUFFER: return &gl->copyRead;
    case GL_COPY_WRITE_BUFFER: return &gl->copyWrite;
    case GL_TRANSFORM_BUFFER: return &gl->transformBuffer;
    case GL_STORAGE_BUFFER: return gl->isLatest ? &gl->storageBuffer : NULL;
    case GL_INDIRECT_BUFFER: return gl->isLatest ? &gl->indirectBuffer : NULL;
    default: return NULL;
    }
}

GlTexture **textureFor(Gl *gl, int target) {
    switch (target) {
    case GL_TEXTURE_2D: return &gl->units[gl->unit].flat;
    case GL_TEXTURE_3D: return &gl->units[gl->unit].deep;
    case GL_TEXTURE_2D_ARRAY: return &gl->units[gl->unit].layers;
    case GL_TEXTURE_CUBE_MAP: return &gl->units[gl->unit].cube;
    default: return target >= GL_CUBE_FACES && target < GL_CUBE_FACES + 6 ? &gl->units[gl->unit].cube : NULL;
    }
}

int faceFor(int target) { return target >= GL_CUBE_FACES && target < GL_CUBE_FACES + 6 ? target - GL_CUBE_FACES : 0; }

int changeLooking(Looking *looking, int what, double value) {
    int whole = value > -2e9 && value < 2e9 ? (int)value : 0;
    switch (what) {
    case GL_MAG_FILTER: looking->magnified = whole; return 1;
    case GL_MIN_FILTER: looking->minimum = whole; return 1;
    case GL_WRAP_S: case GL_WRAP_T: looking->wrap[what - GL_WRAP_S] = whole; return 1;
    case GL_WRAP_R: looking->wrap[2] = whole; return 1;
    case GL_MIN_LOD: looking->leastLevel = (float)value; return 1;
    case GL_MAX_LOD: looking->mostLevel = (float)value; return 1;
    case GL_BASE_LEVEL: looking->base = whole < 0 ? 0 : whole; return 1;
    case GL_MAX_LEVEL: looking->most = whole < 0 ? 0 : whole; return 1;
    case GL_COMPARE_MODE: looking->compares = whole != 0; return 1;
    case GL_COMPARE_FUNC: looking->compareFunction = whole; return 1;
    default: return what == 0x84FE;     // how slanted it may be seen: it makes no difference here
    }
}

int isCaptured(const Gl *gl, const GlProgram *program) { // some transform feedback still goes on with it
    for (const Thing *thing = gl->things; thing; thing = thing->next) if (thing->kind == ThingTransform && ((const GlTransform *)thing)->isActive && ((const GlTransform *)thing)->program == program) return 1;
    return 0;
}

void setUniform(Gl *gl, const GlPlace *place, const Word *words, int have, int size, enum BasicKind kind) {
    GlProgram *program = place->program;
    if (program != gl->program || place->uniform >= program->uniformCount) { glFail(gl, GL_INVALID_OPERATION); return; }
    const GlUniform *uniform = &program->uniformList[place->uniform];
    const ShaderField *any = fieldOf(uniform);
    if (any->image || uniform->words != size || (any->kind == KindFloat && kind != KindFloat) || (any->kind == KindSampler && kind != KindWhole) || ((any->kind == KindWhole || any->kind == KindUnsigned) && any->kind != kind)) { glFail(gl, GL_INVALID_OPERATION); return; }
    if (have < size || have % size) { glFail(gl, GL_INVALID_VALUE); return; }
    for (int side = 0; side < 2; side++) {
        const ShaderField *field = uniform->fields[side];
        if (!field) continue;
        Word *to = program->uniforms[side] + field->slot;
        for (int index = 0; index < have && place->element * size + index < uniform->count * size; index++) to[place->element * size + index] = any->kind == KindTruth ? (Word){ .u = kind == KindFloat ? words[index].f != 0 : words[index].u != 0 } : words[index];
    }
}

void *makeGlThing(Gl *gl, enum ThingKind kind, int type) {
    static const size_t sizes[] = { 0, sizeof(GlBuffer), sizeof(GlTexture), sizeof(GlRenderbuffer), sizeof(GlFramebuffer), sizeof(GlShader), sizeof(GlProgram), sizeof(GlArrays), sizeof(GlSampler), sizeof(GlQuery), sizeof(Thing), 0, sizeof(GlTransform) };
    static const Looking usual = { .minimum = 0x2702, .magnified = GL_LINEAR, .wrap = { GL_REPEAT, GL_REPEAT, GL_REPEAT }, .compareFunction = GL_LEQUAL, .most = 1000, .leastLevel = -1000, .mostLevel = 1000 };
    Thing *thing = addThing(gl, kind, sizes[kind]);
    if (!thing) return NULL;
    if (kind == ThingShader) ((GlShader *)thing)->type = type;
    if (kind == ThingBuffer) ((GlBuffer *)thing)->usage = 0x88E4;
    if (kind == ThingRenderbuffer) ((GlRenderbuffer *)thing)->format = 0x8056;
    if (kind == ThingTexture) ((GlTexture *)thing)->looking = usual;
    if (kind == ThingSampler) ((GlSampler *)thing)->looking = usual;
    if (kind == ThingFramebuffer) for (int index = 1; index < COLORS; index++) ((GlFramebuffer *)thing)->draws[index] = -1;
    if (kind == ThingArrays) for (int index = 0; index < ATTRIBUTES; index++) { ((GlArrays *)thing)->arrays[index].size = 4; ((GlArrays *)thing)->arrays[index].type = GL_FLOAT; }
    return thing;
}

void unbindGlThing(Gl *gl, Thing *thing) {
    thing->isGone = 1;
    void **const bound[] = { (void **)&gl->arrayBuffer, (void **)&gl->packBuffer, (void **)&gl->unpackBuffer, (void **)&gl->uniformBuffer, (void **)&gl->copyRead, (void **)&gl->copyWrite, (void **)&gl->transformBuffer, (void **)&gl->renderbuffer, (void **)&gl->drawn, (void **)&gl->read, (void **)&gl->query, (void **)&gl->countsWritten, (void **)&gl->storageBuffer, (void **)&gl->indirectBuffer };
    for (size_t index = 0; index < sizeof bound / sizeof bound[0]; index++) if (*bound[index] == thing) *bound[index] = NULL;
    for (int index = 0; index < STORAGE_BINDINGS; index++) if ((Thing *)gl->storageBindings[index].buffer == thing) gl->storageBindings[index].buffer = NULL;
    for (int unit = 0; unit < IMAGE_UNITS; unit++) if ((Thing *)gl->images[unit].texture == thing) gl->images[unit].texture = NULL;
}

void endGlThing(Gl *gl, Thing *thing) {
    int kind = (int)thing->kind;
    if (kind == ThingProgram && gl->program == (GlProgram *)thing) return;     // it is still in use
    if (kind == ThingTransform && ((GlTransform *)thing)->isActive) { glFail(gl, GL_INVALID_OPERATION); return; };
    unbindGlThing(gl, thing);
    switch (kind) {
    case ThingBuffer: { GlBuffer *buffer = (GlBuffer *)thing; forgetOnCard(buffer->card, 1); buffer->card = 0; buffer->isSent = buffer->isOnCard = 0; free(buffer->bytes); buffer->bytes = NULL; buffer->length = 0; if (gl->arrays->elements == buffer) gl->arrays->elements = NULL; for (int index = 0; index < ATTRIBUTES; index++) if (gl->arrays->arrays[index].buffer == buffer) gl->arrays->arrays[index].buffer = NULL; for (int index = 0; index < UNIFORM_BINDINGS; index++) if (gl->uniformBindings[index].buffer == buffer) gl->uniformBindings[index].buffer = NULL; for (int index = 0; index < CAPTURES; index++) if (gl->transform->parts[index].buffer == buffer) gl->transform->parts[index].buffer = NULL; break; }
    case ThingTexture: forgetOnCard(((GlTexture *)thing)->card, 0); ((GlTexture *)thing)->card = 0; for (int face = 0; face < 6; face++) for (int level = 0; level < LEVELS; level++) freePlane(&((GlTexture *)thing)->levels[face][level]); for (int unit = 0; unit < UNITS; unit++) { if ((Thing *)gl->units[unit].flat == thing) gl->units[unit].flat = NULL; if ((Thing *)gl->units[unit].cube == thing) gl->units[unit].cube = NULL; if ((Thing *)gl->units[unit].deep == thing) gl->units[unit].deep = NULL; if ((Thing *)gl->units[unit].layers == thing) gl->units[unit].layers = NULL; } break;
    case ThingRenderbuffer: freePlane(&((GlRenderbuffer *)thing)->plane); break;
    case ThingProgram: forgetProgram((GlProgram *)thing); break;
    case ThingArrays: if ((Thing *)gl->arrays == thing) gl->arrays = gl->ownArrays; break;
    case ThingTransform: if ((Thing *)gl->transform == thing) gl->transform = gl->ownTransform; break;
    case ThingQuery: forgetCountOnCard((GlQuery *)thing); break;
    case ThingSampler: for (int unit = 0; unit < UNITS; unit++) if ((Thing *)gl->units[unit].sampler == thing) gl->units[unit].sampler = NULL; break;
    default: break;
    }
}

int glLimit(int what, int *value) {
    static const struct { int name, value; } fixed[] = {
        { 0x0D33, 8192 }, { 0x851C, 8192 }, { 0x84E8, 8192 }, { 0x8073, 2048 }, { 0x88FF, 2048 }, { 0x8869, ATTRIBUTES }, { 0x8872, 16 }, { 0x8B4C, 16 }, { 0x8B4D, 32 }, { 0x8DFB, 1024 }, { 0x8DFD, 1024 }, { 0x8DFC, 30 }, { 0x8B49, 4096 }, { 0x8B4A, 4096 }, { 0x8B4B, 120 }, { 0x9122, 128 }, { 0x9125, 124 },
        { 0x8824, COLORS }, { 0x8CDF, COLORS }, { 0x8D57, 4 }, { 0x8A2F, UNIFORM_BINDINGS }, { 0x8A2B, 12 }, { 0x8A2D, 12 }, { 0x8A2E, 24 }, { 0x8A30, 65536 }, { 0x8A34, 4 }, { 0x80E8, 1 << 24 }, { 0x80E9, 1 << 24 }, { 0x8D6B, 0x7FFFFFFF }, { 0x84FD, 2 }, { 0x9111, 0 }, { 0x8C80, 4 }, { 0x8C8A, CAPTURED_WORDS }, { 0x8C8B, CAPTURES }, { 0x8904, -8 }, { 0x8905, 7 },
        { 0xD52, 8 }, { 0xD53, 8 }, { 0xD54, 8 }, { 0xD50, 4 }, { 0x8B9A, GL_UNSIGNED_BYTE }, { 0x8B9B, GL_RGBA }, { 0x8A33, 200000 }, { 0x8A31, 200000 } };
    for (size_t index = 0; index < sizeof fixed / sizeof fixed[0]; index++) if (fixed[index].name == what) { *value = fixed[index].value; return 1; }
    return 0;
}

int findUniform(const GlProgram *program, const char *name, int *place) {
    int element = 0, found = -1;
    size_t length = strlen(name);
    if (length > 2 && name[length - 1] == ']') { const char *open = strrchr(name, '['); if (open) { element = atoi(open + 1); length = (size_t)(open - name); } }
    for (int index = 0; program && index < program->uniformCount; index++) {
        const GlUniform *uniform = &program->uniformList[index];
        if (strncmp(uniform->name, name, length) == 0 && !uniform->name[length] && fieldOf(uniform)->block < 0 && element >= 0 && element < uniform->count && (!name[length] || fieldOf(uniform)->isArray)) found = index;
    }
    *place = element;
    return found;
}
