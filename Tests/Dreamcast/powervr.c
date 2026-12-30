// The Dreamcast's graphics chip by Facet3D, in X51: lists as a game tells them, and what is seen then. Wrong things are said with DIFF.
#include <stdio.h>
#include <string.h>
#include "PowerVR.h"

static Dreamcast *machine;
static PowerVR *chip;
static const Surface *shown;

static uint32_t bitsOf(float value) { uint32_t bits; memcpy(&bits, &value, 4); return bits; }
static void tell(const uint32_t *words, int count) { machine->cpu.bus.burst(machine, 0x10000000, words); if (count > 8) machine->cpu.bus.burst(machine, 0x10000000, words + 8); }
static void polygon(uint32_t control, uint32_t isp, uint32_t tsp, uint32_t tcw) { const uint32_t w[8] = { 0x80000000u | control, isp, tsp, tcw }; tell(w, 8); }
static void corner(int isLast, float x, float y, float z, float u, float v, uint32_t color, uint32_t offset) { const uint32_t w[8] = { 0xE0000000u | (uint32_t)isLast << 28, bitsOf(x), bitsOf(y), bitsOf(z), bitsOf(u), bitsOf(v), color, offset }; tell(w, 8); }
static void square(float left, float top, float right, float bottom, float z, uint32_t color) { corner(0, left, top, z, 0, 0, color, 0); corner(0, left, bottom, z, 0, 1, color, 0); corner(0, right, top, z, 1, 0, color, 0); corner(1, right, bottom, z, 1, 1, color, 0); }
static void endList(void) { const uint32_t w[8] = { 0 }; tell(w, 8); }
static void set(uint32_t address, uint32_t value) { machine->cpu.bus.write(machine, 0xA0000000u | address, value, 4); }
static void finish(void) { set(0x5F8014, 1); shown = f3Show(pvrSpace(chip), 1); set(0x5F8144, 0x80000000u); if (f3Report(pvrSpace(chip)).failed) printf("DIFF something was not drawn\n"); }
static int near(int one, int other) { return one - other <= 3 && other - one <= 3; }
static void seen(const char *name, int x, int y, int red, int green, int blue) {
    static const uint8_t none[4];
    const uint8_t *four = shown ? (const uint8_t *)shown->memory + (size_t)y * shown->bytesPerRow + (size_t)x * 4 : none;
    if (!near(four[1], red) || !near(four[2], green) || !near(four[3], blue)) printf("DIFF %s at %d, %d is %d %d %d, not %d %d %d\n", name, x, y, four[1], four[2], four[3], red, green, blue);
}

#define DEPTH (6u << 29)                    // nearer or as near
#define MIXES (4u << 29 | 5u << 26 | 1u << 20)      // by alpha
#define OPAQUE 0x00000000u
#define TRANSPARENT 0x02000000u
#define PUNCHED 0x04000000u

int main(void) {
    char problem[300] = "";
    machine = dcOpen(); chip = pvrOpen(1, problem, sizeof problem);
    if (!machine || !chip) { printf("%s\npowervr done\n", problem); return 1; }
    dcStart(machine, "", 1); machine->draw = pvrDraw; machine->context = chip;
    set(0x5F8144, 0x80000000u);

    // Behind everything: gray, by the two ways to the memory.
    machine->cpu.bus.write(machine, 0xA5000018, 0xFF404040, 4);
    finish(); seen("behind", 320, 240, 64, 64, 64);

    // The nearer one is seen, whatever the order; three kinds of distance.
    polygon(OPAQUE, DEPTH, 0, 0); square(100, 100, 300, 300, 0.5f, 0xFFFF0000); square(200, 200, 400, 400, 0.001f, 0xFF00FF00); square(150, 150, 250, 250, 90, 0xFF0000FF); endList();
    finish(); seen("red", 120, 120, 255, 0, 0); seen("green behind it", 350, 350, 0, 255, 0); seen("red before green", 280, 280, 255, 0, 0); seen("blue before all", 220, 220, 0, 0, 255); seen("beside them", 50, 50, 64, 64, 64);

    // Transparent, told in the wrong order: white over red over black, far to near.
    polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF000000); endList();
    polygon(TRANSPARENT, DEPTH, MIXES, 0); square(100, 100, 300, 300, 0.9f, 0x80FFFFFF); square(100, 100, 300, 300, 0.5f, 0x80FF0000); square(400, 100, 500, 300, 0.001f, 0xFFFFFFFF); endList();
    finish(); seen("sorted", 200, 200, 191, 128, 128); seen("transparent, but behind", 450, 200, 0, 0, 0);
    // Two that go through each other: at each side another one is in front.
    polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF000000); endList();
    polygon(TRANSPARENT, DEPTH, MIXES, 0);
    corner(0, 100, 100, 0.9f, 0, 0, 0x80FFFFFF, 0); corner(0, 100, 300, 0.9f, 0, 0, 0x80FFFFFF, 0); corner(0, 300, 100, 0.1f, 0, 0, 0x80FFFFFF, 0); corner(1, 300, 300, 0.1f, 0, 0, 0x80FFFFFF, 0);
    corner(0, 100, 100, 0.1f, 0, 0, 0x80FF0000, 0); corner(0, 100, 300, 0.1f, 0, 0, 0x80FF0000, 0); corner(0, 300, 100, 0.9f, 0, 0, 0x80FF0000, 0); corner(1, 300, 300, 0.9f, 0, 0, 0x80FF0000, 0); endList();
    finish(); seen("white in front", 110, 200, 191, 128, 128); seen("red in front", 290, 200, 192, 64, 64);
    // A score that is a million times nearer does not crowd the rest together; what leans is in it.
    polygon(OPAQUE, DEPTH, 0, 0); square(400, 400, 500, 450, 1000000, 0xFF00FFFF); square(410, 410, 420, 420, 2000000, 0xFF0000FF); square(100, 100, 300, 300, 0.00101f, 0xFFFF0000); square(100, 100, 300, 300, 0.00100f, 0xFF00FF00);
    corner(0, 100, 350, 0.002f, 0, 0, 0xFFFFFFFF, 0); corner(0, 100, 450, 0.002f, 0, 0, 0xFFFFFFFF, 0); corner(1, 300, 350, 0.001f, 0, 0, 0xFFFFFFFF, 0); endList();
    finish(); seen("the score", 480, 440, 0, 255, 255); seen("in the score", 415, 415, 0, 0, 255); seen("a little nearer", 200, 200, 255, 0, 0);
    // Another size, and a part of the picture by tiles of 32.
    pvrResize(chip, 320, 240, 2);
    { const uint32_t clip[8] = { 0x20000000u, 0, 0, 0, 2, 2, 4, 4 }; tell(clip, 8); }
    polygon(OPAQUE | 2u << 16, DEPTH, 0, 0); square(0, 0, 640, 480, 0.5f, 0xFFFF0000); endList();
    finish(); if (!shown || shown->width != 320 || shown->scale != 2) printf("DIFF of another size is %d, %d\n", shown ? shown->width : 0, shown ? shown->scale : 0);
    seen("in the tiles", 70, 70, 255, 0, 0); seen("their other end", 156, 156, 255, 0, 0); seen("left of them", 60, 100, 64, 64, 64); seen("under them", 100, 164, 64, 64, 64);
    pvrResize(chip, 640, 480, 1);

    set(0x5F8098, 1);                       // as the program sorted them
    polygon(TRANSPARENT, DEPTH, MIXES, 0); square(100, 100, 300, 300, 0.5f, 0x80FFFFFF); square(100, 100, 300, 300, 0.5f, 0x80FF0000); endList();
    finish(); seen("not sorted", 200, 200, 208, 80, 80);
    set(0x5F8098, 0);

    // Textures: 8 x 8, twisted, 4444: the left half opaque green, the right one clear; as punch-through.
    for (uint32_t index = 0; index < 64; index++) { uint32_t x = (index >> 1 & 1) | (index >> 3 & 1) << 1 | (index >> 5 & 1) << 2; machine->cpu.bus.write(machine, 0xA4100000 + index * 2, x < 4 ? 0xF0F0 : 0x0F00, 2); }
    set(0x5F811C, 0x80);
    polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF0000FF); endList();
    polygon(PUNCHED | 8, DEPTH, 3u << 6 | 1u << 20, 2u << 27 | 0x100000 >> 3); square(100, 100, 300, 300, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("the texture's left", 150, 200, 0, 255, 0); seen("its right is clear", 250, 200, 0, 0, 255);

    // Rows one after the other, 565, with an offset color; and 8 bits with a palette.
    for (uint32_t index = 0; index < 64; index++) { machine->cpu.bus.write(machine, 0xA4101000 + index * 2, index / 8 < 4 ? 0xF800 : 0x001F, 2); machine->cpu.bus.write(machine, 0xA4102000 + index, index < 32 ? 1 : 2, 1); }
    set(0x5F8108, 3); set(0x5F9000 + 257 * 4, 0xFF102030); set(0x5F9000 + 258 * 4, 0xFFFFFF00);
    polygon(OPAQUE | 8 | 4 | 2, DEPTH, 1u << 6, 1u << 27 | 1u << 26 | 0x101000 >> 3);
    corner(0, 100, 100, 0.5f, 0, 0, 0xFFFFFFFF, 0x00004000); corner(0, 100, 300, 0.5f, 0, 1, 0xFFFFFFFF, 0x00004000); corner(0, 300, 100, 0.5f, 1, 0, 0xFFFFFFFF, 0x00004000); corner(1, 300, 300, 0.5f, 1, 1, 0xFFFFFFFF, 0x00004000);
    polygon(OPAQUE | 8, DEPTH, 1u << 6, 6u << 27 | 1u << 25 | 0x102000 >> 3); square(400, 100, 600, 300, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("rows, above", 200, 150, 255, 64, 0); seen("rows, below", 200, 250, 0, 64, 255); seen("a palette, left", 450, 200, 16, 32, 48); seen("a palette, right", 550, 200, 255, 255, 0);

    // Larger than it was made for, and smooth: at its edges there is nothing of its other side, where the texture begins again; of a polygon and of a sprite.
    pvrResize(chip, 640, 480, 2);
    polygon(OPAQUE | 8, DEPTH, 1u << 13 | 1u << 6, 1u << 27 | 1u << 26 | 0x101000 >> 3); square(100, 100, 164, 164, 0.5f, 0xFFFFFFFF);
    { const uint32_t head[8] = { 0xA0000009u, DEPTH, 1u << 13 | 1u << 6, 1u << 27 | 1u << 26 | 0x101000 >> 3, 0xFFFFFFFF, 0 }, w[16] = { 0xF0000000u, bitsOf(200), bitsOf(100), bitsOf(0.5f), bitsOf(264), bitsOf(100), bitsOf(0.5f), bitsOf(264), bitsOf(164), bitsOf(0.5f), bitsOf(200), bitsOf(164), 0, 0x00000000, 0x3F800000, 0x3F803F80 }; tell(head, 8); tell(w, 16); }
    endList(); finish();
    seen("its first row", 260, 200, 255, 0, 0); seen("its last row", 260, 327, 0, 0, 255); seen("a sprite's first row", 460, 200, 255, 0, 0); seen("a sprite's last row", 460, 327, 0, 0, 255); seen("smooth inside", 260, 264, 120, 0, 135);
    pvrResize(chip, 640, 480, 1);

    // Original pixels: 640 x 480, each of them a block of 3 x 3 with one color, also at a slanted edge; and a texture of the same size texel for texel.
    pvrOptions(chip, PvrOriginal); pvrResize(chip, 640, 480, 3);
    for (int isSmooth = 0; isSmooth < 2; isSmooth++) {
        pvrOptions(chip, PvrOriginal | (isSmooth ? PvrSmooth : 0));
        polygon(OPAQUE, DEPTH, 0, 0); corner(0, 300, 50, 0.4f, 0, 0, 0xFFFFFFFF, 0); corner(0, 300, 450, 0.4f, 0, 0, 0xFFFFFFFF, 0); corner(1, 500, 50, 0.4f, 0, 0, 0xFFFFFFFF, 0);
        polygon(OPAQUE | 8, DEPTH, 1u << 13 | 1u << 6, 1u << 27 | 1u << 26 | 0x101000 >> 3); square(100, 100, 108, 108, 0.5f, 0xFFFFFFFF); endList();
        polygon(TRANSPARENT, DEPTH, MIXES, 0); square(10, 10, 50, 50, 0.9f, 0x80FFFFFF); square(10, 10, 50, 50, 0.5f, 0x80FF0000); endList(); finish();
        int broken = 0, between = 0;
        for (int y = 0; shown && y < 1440; y++) for (int x = 0; x < 1920; x++) {
            const uint8_t *row = (const uint8_t *)shown->memory + (size_t)y * shown->bytesPerRow, *first = (const uint8_t *)shown->memory + (size_t)(y / 3 * 3) * shown->bytesPerRow + (size_t)(x / 3 * 3) * 4;
            broken += memcmp(row + (size_t)x * 4 + 1, first + 1, 3) != 0;
            if (x > 900 && x < 1500) between += row[x * 4 + 1] > 70 && row[x * 4 + 1] < 250;
        }
        if (!shown || broken) printf("DIFF %d pixels are not as the first of their block\n", broken);
        if (isSmooth ? between < 1000 : between != 0) printf("DIFF %d pixels are between the triangle and what is behind it\n", between);
        seen("texel 3", 103 * 3 + 1, 103 * 3 + 1, isSmooth ? 223 : 255, 0, isSmooth ? 32 : 0); seen("texel 4", 103 * 3 + 1, 104 * 3 + 1, isSmooth ? 32 : 0, 0, isSmooth ? 223 : 255);     // four places are not quite in the middle of a texel seen("sorted, too", 90, 90, 207, 144, 144);
    }
    // As many pixels as are shown, each the middle of four.
    pvrOptions(chip, PvrSmooth); pvrResize(chip, 640, 480, 1);
    polygon(OPAQUE, DEPTH, 0, 0); square(100.5f, 100, 200, 200, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("half a pixel", 100, 150, 160, 160, 160); seen("a whole one", 101, 150, 255, 255, 255); seen("none", 99, 150, 64, 64, 64); seen("the right way up", 150, 210, 64, 64, 64);
    // Smaller pictures of a texture, twisted, 565: 8 x 8 red, 4 x 4 green, 2 x 2 blue; and packed, by a book with those colors.
    pvrOptions(chip, 0);
    for (uint32_t index = 0; index < 88; index++) machine->cpu.bus.write(machine, 0xA4120000 + index * 2, index < 4 ? 0xFFFF : index < 8 ? 0x001F : index < 24 ? 0x07E0 : 0xF800, 2);
    for (uint32_t index = 0; index < 12; index++) machine->cpu.bus.write(machine, 0xA4130000 + index * 2, index < 4 ? 0x001F : index < 8 ? 0x07E0 : 0xF800, 2);
    for (uint32_t index = 0; index < 22; index++) machine->cpu.bus.write(machine, 0xA4130800 + index, index < 2 ? 0 : index < 6 ? 1 : 2, 1);
    for (int isDistant = 0; isDistant < 2; isDistant++) {
        pvrOptions(chip, isDistant ? PvrDistant : 0);
        for (int isPacked = 0; isPacked < 2; isPacked++) {
            float top = isPacked ? 200 : 100;
            polygon(OPAQUE | 8, DEPTH, 1u << 13 | 1u << 6, 1u << 31 | (uint32_t)isPacked << 30 | 1u << 27 | (isPacked ? 0x130000 : 0x120000) >> 3);
            square(100, top, 108, top + 8, 0.5f, 0xFFFFFFFF); square(200, top, 204, top + 4, 0.5f, 0xFFFFFFFF); square(300, top, 302, top + 2, 0.5f, 0xFFFFFFFF);
        }
        endList(); finish();
        for (int y = 101; y < 202; y += 100) { seen("near", 103, y + 2, 255, 0, 0); seen("farther", 201, y, isDistant ? 0 : 255, isDistant ? 255 : 0, 0); seen("far", 300, y, isDistant ? 0 : 255, 0, isDistant ? 255 : 0); }
    }
    pvrOptions(chip, 0);

    // Wide, with a scene of 60 triangles that lean: the score is at both sides and in the middle, three quarters as wide, pieces that touch each other together.
    pvrOptions(chip, PvrPinned); machine->isWide = 1; machine->wideAt = 4;
    for (int kind = 0; kind < 5; kind++) { // played; a menu with a scene; one without; a program that is not known; and a table before a scene, without the gear
        machine->wideAt = kind == 3 ? 0 : 4;
        polygon(OPAQUE, DEPTH, 0, 0);
        if (kind != 2) for (int index = 0; index < 60; index++) { corner(0, 0, 440, 0.01f, 0, 0, 0xFF0000FF, 0); corner(0, 0, 470, 0.01f, 0, 0, 0xFF0000FF, 0); corner(1, 640, 470, 0.02f, 0, 0, 0xFF0000FF, 0); }
        endList();
        polygon(TRANSPARENT, DEPTH, MIXES, 0); square(40, 20, 140, 100, 20, 0xFFFF0000); square(400, 20, 520, 60, 10, 0xFF00FF00); square(520, 20, 640, 60, 5, 0xFFFFFF00); square(280, 200, 360, 260, 5, 0xFFFFFFFF); square(200, 300, 300, 340, 0.02f, 0xFFFF00FF);
        if (kind != 4) square(550, 390, 610, 450, 5, 0xFFFFFFFF); else square(440, 378, 456, 410, 5, 0xFFFFFFFF);         // or a letter there
        square(16, 270, 56, 286, 5, 0xFF00FFFF);         // small text at the left
        square(200, 200, 232, 232, 5, 0xFF0000FF);       // a sign in the scene
        if (kind == 1) square(0, 400, 640, 420, 1, 0xFF00FFFF);
        endList(); finish();
        int isPlayed = kind == 0, isMenu = kind == 1 || kind == 2, isMiddle = isMenu || kind == 4, x[] = { 32, 103, 462, 548, 552, 638, 292, 348 }, menu[] = { 112, 183, 382, 468, 472, 558, 292, 348 }, usual[] = { 42, 138, 402, 518, 522, 638, 282, 358 }, colors[4][3] = { { 255, 0, 0 }, { 0, 255, 0 }, { 255, 255, 0 }, { 255, 255, 255 } };
        for (int index = 0; index < 8; index++) seen("a piece of the score", (isPlayed ? x : isMiddle ? menu : usual)[index], index < 6 ? 40 : 230, colors[index / 2][0], colors[index / 2][1], colors[index / 2][2]);
        if (kind != 3) { seen("left of the middle", 285, 230, 64, 64, 64); seen("right of it", 355, 230, 64, 64, 64); seen("left of the right one", (isPlayed ? x : menu)[2] - 5, 40, 64, 64, 64); }
        seen("a sign", isPlayed ? 206 : isMiddle ? 232 : 202, 216, 0, 0, 255); seen("its other end", isPlayed ? 226 : isMiddle ? 252 : 230, 216, 0, 0, 255);
        seen("small text", isPlayed ? 13 : isMiddle ? 94 : 18, 280, 0, 255, 255); seen("its end", isPlayed ? 40 : isMiddle ? 120 : 54, 280, 0, 255, 255);
        seen("smoke in the scene", isMenu ? 232 : 202, 320, 255, 0, 255);
        if (isMenu) seen("not in a menu", 215, 320, 64, 64, 64);
        if (kind != 2) seen("the scene", isMenu ? 85 : 5, 460, 0, 0, 255);
        if (kind == 1) { seen("a line", 85, 410, 0, 255, 255); seen("beside the menu", 75, 410, 64, 64, 64); seen("the scene beside it", 40, 460, 64, 64, 64); }
    }
    // It gets dark everywhere, also beside a menu.
    machine->wideAt = 4;
    polygon(TRANSPARENT, DEPTH, MIXES, 0); square(0, 0, 640, 480, 5, 0xFF000000); endList();
    finish(); seen("dark at the left", 2, 240, 0, 0, 0); seen("dark at the right", 637, 240, 0, 0, 0);
    machine->isWide = 0; machine->wideAt = 0; pvrOptions(chip, 0);

    // Packed: a book with one entry of four texels, all the same.
    for (uint32_t index = 0; index < 4; index++) machine->cpu.bus.write(machine, 0xA4110000 + 5 * 8 + index * 2, 0x07E0, 2);
    for (uint32_t index = 0; index < 16; index++) machine->cpu.bus.write(machine, 0xA4110800 + index, 5, 1);
    polygon(OPAQUE | 8, DEPTH, 1u << 6, 1u << 30 | 1u << 27 | 0x110000 >> 3); square(100, 100, 300, 300, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("packed", 200, 200, 0, 255, 0);

    // A sprite, light by numbers, and what is turned away.
    { const uint32_t head[8] = { 0xA0000000u, DEPTH, 0, 0, 0xFFFF8000, 0 }, w[16] = { 0xF0000000u, bitsOf(100), bitsOf(100), bitsOf(0.5f), bitsOf(300), bitsOf(100), bitsOf(0.5f), bitsOf(300), bitsOf(300), bitsOf(0.5f), bitsOf(100), bitsOf(300) }; tell(head, 8); tell(w, 16); }
    { const uint32_t head[8] = { 0x80000020u, DEPTH, 0, 0, bitsOf(1), bitsOf(1), bitsOf(0.5f), bitsOf(0) }; tell(head, 8); for (int index = 0; index < 4; index++) { const uint32_t w[8] = { 0xE0000000u | (uint32_t)(index == 3) << 28, bitsOf(index & 2 ? 600 : 400), bitsOf(index & 1 ? 300 : 100), bitsOf(0.5f), 0, 0, bitsOf(0.5f) }; tell(w, 8); } }
    polygon(OPAQUE, DEPTH | 2u << 27, 0, 0); square(0, 350, 100, 450, 0.5f, 0xFFFFFFFF); polygon(OPAQUE, DEPTH | 3u << 27, 0, 0); square(200, 350, 300, 450, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("a sprite", 200, 200, 255, 128, 0); seen("its fourth corner", 110, 290, 255, 128, 0); seen("half the light", 500, 200, 128, 64, 0);
    int first = ((const uint8_t *)shown->memory)[(size_t)400 * shown->bytesPerRow + 50 * 4 + 1] == 255, second = ((const uint8_t *)shown->memory)[(size_t)400 * shown->bytesPerRow + 250 * 4 + 1] == 255;
    if (first || !second) printf("DIFF of two that are turned round one way, %s\n", first && second ? "both are seen" : first ? "the wrong one is seen" : "none is seen");

    F3Report report = f3Report(pvrSpace(chip));
    printf("%u pictures, %u draws, %u merged, %u failed\npowervr done\n", (unsigned)report.pictures, (unsigned)report.draws, (unsigned)report.merged, (unsigned)report.failed);
    pvrClose(chip); dcClose(machine);
    return 0;
}
