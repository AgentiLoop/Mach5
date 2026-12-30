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

static void volume(uint32_t kind, float left, float right, float near_, float far_) { // a box without sides: they are seen from their edge
    for (int part = 0; part < 4; part++) {
        float z = part < 2 ? near_ : far_;
        int isLast = part == 3;
        if (part == 0 || isLast) { const uint32_t head[8] = { 0x81000000u, (isLast ? kind : 0) << 29 }; tell(head, 8); }
        const uint32_t w[16] = { 0xF0000000u, bitsOf(part & 1 ? right : left), bitsOf(part & 1 ? 300 : 100), bitsOf(z), bitsOf(left), bitsOf(300), bitsOf(z), bitsOf(right), bitsOf(100), bitsOf(z) };
        tell(w, 16);
    }
}
static void both(int isLast, float x, float y, uint32_t color, uint32_t other) { const uint32_t w[8] = { 0xE0000000u | (uint32_t)isLast << 28, bitsOf(x), bitsOf(y), bitsOf(0.5f), color, other }; tell(w, 8); }
static void aside(void) { set(0x5F8014, 1); set(0x5F8144, 0x80000000u); }

static void effects(void) {
    // Fog by the distance: at 0.5 the table's number 112, halfway to the next one at 0.515625; by the corners; and only fog. And none without the option.
    pvrOptions(chip, 0);
    set(0x5F80B0, 0x0000FF); set(0x5F80B4, 0x00FF00); set(0x5F80B8, 0x8008); set(0x5F8200 + 112 * 4, 0x8040); set(0x5F8200 + 113 * 4, 0x40FF); set(0x5F8200 + 127 * 4, 0xFFFF);
    for (int isOn = 0; isOn < 2; isOn++) {
        pvrOptions(chip, isOn ? PvrFog : 0);
        polygon(OPAQUE, DEPTH, 0, 0); square(100, 100, 200, 200, 0.5f, 0xFFFF0000); square(200, 100, 300, 200, 0.515625f, 0xFFFF0000); square(300, 100, 400, 200, 20, 0xFFFF0000); square(400, 100, 500, 200, 0.0001f, 0xFFFF0000);
        polygon(OPAQUE, DEPTH, 2u << 22, 0); square(100, 200, 200, 300, 0.5f, 0xFFFF0000);
        polygon(OPAQUE | 8 | 4, DEPTH, 1u << 22 | 1u << 6 | 1u << 20, 7u << 27); corner(0, 200, 200, 0.5f, 0, 0, 0xFFFF0000, 0x40000000); corner(0, 200, 300, 0.5f, 0, 0, 0xFFFF0000, 0x40000000); corner(0, 300, 200, 0.5f, 0, 0, 0xFFFF0000, 0x40000000); corner(1, 300, 300, 0.5f, 0, 0, 0xFFFF0000, 0x40000000);
        endList();
        polygon(TRANSPARENT, DEPTH, MIXES | 3u << 22, 0); square(300, 200, 400, 300, 0.5f, 0x00FF0000); endList();
        finish();
        seen("fog", 150, 150, isOn ? 127 : 255, 0, isOn ? 128 : 0); seen("fog between two numbers", 250, 150, isOn ? 159 : 255, 0, isOn ? 96 : 0); seen("fog, very near", 350, 150, isOn ? 0 : 255, 0, isOn ? 255 : 0); seen("fog, very far", 450, 150, 255, 0, 0);
        seen("no fog", 150, 250, 255, 0, 0); seen("fog of the corners", 250, 250, isOn ? 191 : 255, isOn ? 64 : 0, 0); seen("only fog", 350, 250, isOn ? 32 : 64, isOn ? 32 : 64, isOn ? 160 : 64);
    }
    set(0x5F80B8, 0);

    // Shadows: half the light in the first volume, and not where the second one ends before what is there, nor where the third says no, nor on what has none.
    for (int kind = 0; kind < 3; kind++) { // without the option; half the light; polygons with two colors
        pvrOptions(chip, kind ? PvrShadows : 0);
        set(0x5F8074, kind == 2 ? 0x80 : 0x180);
        polygon(OPAQUE | 0x80 | (kind == 2 ? 0x40 : 0), DEPTH, 0, 0);
        if (kind == 2) { both(0, 100, 100, 0xFFFFFFFF, 0xFF00FF00); both(0, 100, 200, 0xFFFFFFFF, 0xFF00FF00); both(0, 600, 100, 0xFFFFFFFF, 0xFF00FF00); both(1, 600, 200, 0xFFFFFFFF, 0xFF00FF00); }
        else square(100, 100, 600, 200, 0.5f, 0xFFFFFFFF);
        polygon(OPAQUE, DEPTH, 0, 0); square(100, 200, 600, 300, 0.5f, 0xFFFFFFFF); endList();
        volume(1, 150, 250, 0.9f, 0.1f); volume(1, 200, 300, 0.8f, 0); volume(2, 270, 300, 0.9f, 0.1f); volume(1, 350, 400, 0.9f, 0.7f); volume(1, 450, 500, 0.4f, 0.1f); volume(1, 540, 560, 0.9f, 0.1f); endList();
        polygon(TRANSPARENT, DEPTH, MIXES, 0); square(540, 120, 580, 180, 0.6f, 0x80FF0000); endList();
        finish();
        int r = kind == 0 ? 255 : kind == 1 ? 128 : 0, g = kind == 0 ? 255 : kind == 1 ? 128 : 255;
        seen("before the volumes", 120, 150, 255, 255, 255); seen("in one", 170, 150, r, g, r); seen("in two", 225, 150, r, g, r); seen("in one that goes on for ever", 260, 150, r, g, r); seen("taken away again", 285, 150, 255, 255, 255);
        seen("behind one", 375, 150, 255, 255, 255); seen("before one", 475, 150, 255, 255, 255); seen("one that has no shadow", 170, 250, 255, 255, 255); seen("transparent above the shadow", 550, 150, (r + 257) / 2, g / 2, r / 2); seen("transparent beside it", 570, 150, 255, 127, 127); seen("behind everything", 170, 320, 64, 64, 64);
    }

    // Half the light on what is more than white, which is halved before it ends there; on a texture that covers the color, which is as light as before; and on fog, which is, too.
    set(0x5F8074, 0x180); set(0x5F80B0, 0x0000FF); set(0x5F80B8, 0x8008);
    pvrOptions(chip, PvrShadows | PvrFog);
    polygon(OPAQUE | 0x80 | 8 | 4, DEPTH, 2u << 22 | 1u << 6, 7u << 27);
    for (int part = 0; part < 2; part++) for (int index = 0; index < 4; index++) corner(index == 3, 100 + (float)part * 100 + (index & 2 ? 100.0f : 0), index & 1 ? 200 : 100, 0.5f, 0, 0, 0xFFC08040, part ? 0x00800000 : 0x00200000);
    polygon(OPAQUE | 0x80 | 8, DEPTH, 2u << 22, 7u << 27); square(300, 100, 400, 200, 0.5f, 0xFF000000);
    polygon(OPAQUE | 0x80, DEPTH, 0, 0); square(400, 100, 500, 200, 0.5f, 0xFFFF0000); endList();
    volume(1, 50, 550, 0.9f, 0.1f); endList();
    finish(); seen("half of the sum", 150, 150, 112, 64, 32); seen("half of more than white", 250, 150, 160, 64, 32); seen("a texture alone", 350, 150, 255, 255, 255); seen("fog in the shadow", 450, 150, 64, 0, 128);
    set(0x5F80B8, 0);

    // Each way to mix texture and color, with and without the texture's alpha, something that is added, and leaning, has a program of its own: 4444, half to be seen through, orange.
    pvrOptions(chip, 0);
    for (uint32_t index = 0; index < 64; index++) machine->cpu.bus.write(machine, 0xA4150000 + index * 2, 0x8F80, 2);
    polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF404040); endList();
    for (int way = 0; way < 32; way++) {
        int mix = way & 3, isSolid = way >> 2 & 1, isAdded = way >> 3 & 1, leans = way >> 4 & 1;
        float left = 20 + (float)(way % 8) * 60, top = 20 + (float)(way / 8) * 60;
        polygon(TRANSPARENT | 8 | 4, DEPTH, MIXES | (uint32_t)mix << 6 | (uint32_t)isSolid << 19, 2u << 27 | 1u << 26 | 0x150000 >> 3);
        for (int index = 0; index < 4; index++) corner(index == 3, left + (index & 2 ? 50.0f : 0), top + (index & 1 ? 50.0f : 0), leans && index & 2 ? 0.6f : 0.5f, (float)(index >> 1), (float)(index & 1), 0x80FF8040, isAdded ? 0x00102030 : 0);
    }
    endList(); finish();
    for (int way = 0; way < 32; way++) {
        const double color[4] = { 255, 128, 64, 128 / 255.0 }, added[3] = { 16, 32, 48 };
        double texel[4] = { 255, 136, 0, way >> 2 & 1 ? 1 : 136 / 255.0 }, alpha = (way & 3) < 2 ? texel[3] : (way & 3) == 2 ? color[3] : color[3] * texel[3];
        int is[3];
        for (int part = 0; part < 3; part++) {
            double one = (way & 3) == 0 ? texel[part] : (way & 3) == 2 ? color[part] * (1 - texel[3]) + texel[part] * texel[3] : color[part] * texel[part] / 255;
            if (way >> 3 & 1) one = one + added[part] < 255 ? one + added[part] : 255;
            is[part] = (int)(one * alpha + 64 * (1 - alpha) + 0.5);
        }
        char name[60]; snprintf(name, sizeof name, "way %d to mix, %s%s%s", way & 3, way >> 2 & 1 ? "solid" : "with alpha", way >> 3 & 1 ? ", added" : "", way >> 4 & 1 ? ", leaning" : "");
        seen(name, 20 + way % 8 * 60 + 25, 20 + way / 8 * 60 + 25, is[0], is[1], is[2]);
    }

    // Two ways to mix in turns, from back to front: beside each other they are drawn together, above each other they keep their order. What is outside is not drawn.
    pvrOptions(chip, 0);
    for (int isStacked = 0; isStacked < 2; isStacked++) {
        polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF404040); endList();
        for (int index = 0; index < 20; index++) {
            polygon(TRANSPARENT, DEPTH, index & 1 ? MIXES : 1u << 29 | 1u << 26, 0);
            float left = isStacked ? 100 : 20 + (float)index * 30;
            if (!isStacked || index < 3) square(left, 100, left + 20, 120, 0.1f + (float)index * 0.02f, index & 1 ? 0x80000000 : 0xFF404040);
            square(left, index & 2 ? -50 : 490, left + 20, index & 2 ? 0 : 520, 0.3f, 0xFFFFFFFF);
        }
        endList();
        uint32_t draws = f3Report(pvrSpace(chip)).draws;
        finish();
        draws = f3Report(pvrSpace(chip)).draws - draws;
        if (isStacked) { seen("the third of three above each other", 110, 110, 128, 128, 128); continue; }
        for (int index = 0; index < 20; index++) seen("one of twenty", 30 + index * 30, 110, index & 1 ? 32 : 128, index & 1 ? 32 : 128, index & 1 ? 32 : 128);
        if (draws > 12) printf("DIFF %u draws for things that are beside each other\n", (unsigned)draws);
    }

    // All is flat and near, as a menu: what is nearer is in front, whatever the order; also where two that lean go through each other, which only pixels can say.
    pvrOptions(chip, 0);
    for (int isCrossed = 0; isCrossed < 2; isCrossed++) {
        polygon(TRANSPARENT, DEPTH, MIXES, 0); square(100, 100, 300, 300, 5, 0xFFFFFFFF); square(50, 50, 400, 400, 3.5f, 0xFF0000FF); square(150, 150, 200, 200, 8, 0x80FF0000);
        if (isCrossed) for (int part = 0; part < 2; part++) for (int index = 0; index < 4; index++) corner(index == 3, index & 2 ? 600 : 450, index & 1 ? 200 : 100, ((index & 2) != 0) == part ? 0.9f : 0.3f, 0, 0, part ? 0xFF00FF00 : 0xFFFF0000, 0);
        endList(); finish();
        seen("a letter before its ground", 250, 250, 255, 255, 255); seen("the ground", 60, 250, 0, 0, 255); seen("mixed with the letter", 175, 175, 255, 127, 127);
        if (isCrossed) { seen("one is nearer here", 470, 150, 255, 0, 0); seen("and the other one there", 580, 150, 0, 255, 0); }
    }

    // A texture of bumps, twisted, all of them steep by 45 degrees and to 90: light from there, from the other side, and from above. Mixed with alpha.
    for (uint32_t index = 0; index < 64; index++) machine->cpu.bus.write(machine, 0xA4140000 + index * 2, 0x8040, 2);
    pvrOptions(chip, PvrBumps);
    polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.01f, 0xFF000000); endList();
    for (int light = 0; light < 3; light++) {
        static const uint32_t lights[3] = { 0x2000FF40, 0x8000FFC0, 0x00FF0000 };
        float left = 100 + (float)light * 100;
        polygon(TRANSPARENT | 8 | 4, DEPTH, MIXES | 3u << 6, 4u << 27 | 0x140000 >> 3);
        corner(0, left, 100, 0.5f, 0, 0, 0xFFFFFFFF, lights[light]); corner(0, left, 200, 0.5f, 0, 1, 0xFFFFFFFF, lights[light]); corner(0, left + 100, 100, 0.5f, 1, 0, 0xFFFFFFFF, lights[light]); corner(1, left + 100, 200, 0.5f, 1, 1, 0xFFFFFFFF, lights[light]);
    }
    endList(); finish();
    seen("light from where it looks", 150, 150, 212, 212, 212); seen("from the other side", 250, 150, 0, 0, 0); seen("from above", 350, 150, 181, 181, 181);

    // A picture of 64 x 48 into the texture memory, shown; then once more, with the one before in it.
    for (int scale = 1; scale < 3; scale++) {
        pvrResize(chip, 640, 480, scale); pvrOptions(chip, PvrAsides);
        #define ASIDE_TCW (1u << 27 | 1u << 26 | 0x200000 >> 3)
        #define ASIDE_TSP (1u << 6 | 2u << 22 | 3u << 3 | 3u)
        for (int again = 0; again < 2; again++) {
            set(0x5F8060, 0x1200000); set(0x5F8048, 1); set(0x5F804C, 16); set(0x5F8068, 63u << 16); set(0x5F806C, 47u << 16);
            polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 32, 24, 0.5f, 0xFFFF0000);
            { const uint32_t clip[8] = { 0x20000000u, 0, 0, 0, 1, 0, 1, 0 }; tell(clip, 8); }
            polygon(OPAQUE | 2u << 16, DEPTH, 0, 0); square(0, 0, 640, 480, 0.4f, 0xFF00FF00);
            if (again) { polygon(OPAQUE | 8, DEPTH, ASIDE_TSP, ASIDE_TCW); square(0, 24, 32, 56, 0.6f, 0xFFFFFFFF); }
            endList(); aside();
            set(0x5F8060, 0);
            polygon(OPAQUE | 8, DEPTH, ASIDE_TSP, ASIDE_TCW); square(100, 100, 164, 164, 0.5f, 0xFFFFFFFF); endList();
            finish();
            seen("drawn, its first corner", 105 * scale, 105 * scale, 255, 0, 0); seen("its right, by tiles", 150 * scale, 105 * scale, 0, 255, 0);
            if (again) { seen("the one before in it", 105 * scale, 127 * scale, 255, 0, 0); seen("and its right", 120 * scale, 127 * scale, 0, 255, 0); } else seen("behind it", 105 * scale, 130 * scale, 64, 64, 64);
        }
    }
    // Nobody has written it into the memory until it is wanted in another way, here twisted: the first texels are red. What is written over it counts.
    uint32_t before = machine->cpu.bus.read(machine, 0xA4200000, 2);
    polygon(OPAQUE | 8, DEPTH, ASIDE_TSP, ASIDE_TCW & ~(1u << 26)); square(100, 100, 164, 164, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("twisted", 202, 202, 255, 0, 0);
    uint32_t after = machine->cpu.bus.read(machine, 0xA4200000, 2), side = machine->cpu.bus.read(machine, 0xA4200000 + 40 * 2, 2);
    if (before || after != 0xF800 || side != 0x07E0) printf("DIFF in the memory are %x, %x and %x\n", (unsigned)before, (unsigned)after, (unsigned)side);
    set(0x5F8060, 0x1200000); polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.5f, 0xFFFF0000); endList(); aside(); set(0x5F8060, 0);
    for (uint32_t index = 0; index < 64 * 64; index++) machine->cpu.bus.write(machine, 0xA4200000 + index * 2, 0x001F, 2);
    polygon(OPAQUE | 8, DEPTH, ASIDE_TSP, ASIDE_TCW); square(100, 100, 164, 164, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("written over", 210, 210, 0, 0, 255);
    // Without the option it is not drawn, and nothing else is shown for it.
    uint32_t pictures = f3Report(pvrSpace(chip)).pictures;
    pvrOptions(chip, 0); set(0x5F8060, 0x1200000); polygon(OPAQUE, DEPTH, 0, 0); square(0, 0, 640, 480, 0.5f, 0xFFFF0000); endList(); finish(); set(0x5F8060, 0);
    if (f3Report(pvrSpace(chip)).pictures != pictures) printf("DIFF what is drawn aside was shown\n");
    seen("still the one before", 210, 210, 0, 0, 255);
    pvrResize(chip, 640, 480, 1);
}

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
    // Four samples and what is sorted by pixels in turns; shadows by samples; and then none again.
    for (int isCrossed = 0; isCrossed < 4; isCrossed++) {
        pvrOptions(chip, PvrSmooth | PvrShadows); set(0x5F8074, 0x180);
        polygon(OPAQUE | 0x80, DEPTH, 0, 0); square(100.5f, 100, 400, 300, 0.05f, 0xFFFFFFFF); endList();
        volume(1, 150, 250, 0.9f, 0.01f); endList();
        polygon(TRANSPARENT, DEPTH, MIXES, 0);
        for (int part = 0; part < 2; part++) for (int index = 0; index < 4; index++) corner(index == 3, index & 2 ? 600 : 450, index & 1 ? 200 : 100, ((index & 2) != 0) == part || !(isCrossed & 1) ? 0.9f : 0.3f, 0, 0, part ? 0xFF00FF00 : 0xFFFF0000, 0);
        endList(); finish();
        seen("half a pixel, in turns", 100, 150, 160, 160, 160); seen("a shadow with samples", 200, 150, 128, 128, 128); seen("beside the shadow", 300, 150, 255, 255, 255);
        seen("sorted with samples, left", 470, 150, isCrossed & 1 ? 255 : 0, isCrossed & 1 ? 0 : 255, 0); seen("sorted with samples, right", 580, 150, 0, 255, 0);
    }
    pvrOptions(chip, 0);
    polygon(OPAQUE, DEPTH, 0, 0); square(100.25f, 100, 200, 200, 0.5f, 0xFFFFFFFF); endList();
    finish(); seen("no samples", 100, 150, 255, 255, 255); seen("no samples, beside it", 99, 150, 64, 64, 64);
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

    effects();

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
