// Facet's commands (Facet.h), which GlCard.c writes, for the graphics chip of Apple's M1: this program makes what the chip
// reads, and the kernel's driver (Shared/AgxGpu.h) has it drawn. What is drawn into the same pictures is one pass, which is
// only run when somebody wants to see what it made, or when there is no room for more of it. The chip looks into the
// processor's caches, but it may still be at some passes while this program makes the next: what they look at and draw in
// is left alone until they are done (awaitPass).
//
// Rows of pictures begin at the bottom, as WebGL has them. The four samples of a pixel are side by side.
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Gl.h"
#include "Facet.h"
#include "AgxGpu.h"
#include "X51.h"
#include "AgxCode.h"
#include "AgxList.h"
#include "AgxTexture.h"

// MARK: - Memory that the chip sees too

#define GRAIN 1024u
#define SLAB_BYTES (16u << 20)
#define SLABS 100                       // the driver has room for 128
#define DATA_START 0x2000000000ull
#define PROGRAMS_START (AGX_PROGRAMS + 0x10000000ull)
typedef struct { uint8_t *here; uint64_t seen; uint32_t byteCount, slab; } Block;       // here NULL: there is none
typedef struct { uint8_t *here, *isUsed; uint64_t seen; uint32_t grains, usedGrains, next; int isPrograms; } Slab;

static int file = -1, hasFailed;
static uint8_t *work;                   // the commands, and what belongs to them
static const CardHost *ownHost;
static Slab slabs[SLABS];
static uint64_t nextSeen[2] = { DATA_START, PROGRAMS_START };
typedef struct { Block block; int number; } Leaving;    // number: of the last pass then
static Leaving *leaving;                // what passes may still look at
static int leavingCount, leavingRoom;
static struct { int isOpen, number, done; } passState;     // number: of the one that is open, or was last. All up to `done` are done, as far as is known

static int awaitAll(void);
static int give(const AgxOrder *order) { return !hasFailed && write(file, order, sizeof *order) == sizeof *order; }

static Slab *makeSlab(uint32_t byteCount, int isPrograms) {
    Slab *slab = slabs;
    uint32_t share, all = (byteCount + 2 * AGX_PAGE - 1) & ~(AGX_PAGE - 1);        // a page more: the chip reads ahead
    while (slab < slabs + SLABS && slab->here) slab++;
    if (slab == slabs + SLABS || all < byteCount) return NULL;
    *slab = (Slab){ .here = x51CreateShare(all, X51ShareMain, &share), .isUsed = calloc(1, all / GRAIN), .seen = nextSeen[isPrograms], .grains = (all - AGX_PAGE) / GRAIN, .isPrograms = isPrograms };
    if (slab->here) for (uint32_t byte = 0; byte < all; byte += 4096) *(volatile uint8_t *)(slab->here + byte) = 0;       // so that all of its pages are there
    AgxOrder order = { .kind = AgxShow, .byteCount = all, .memory = (uint64_t)(uintptr_t)slab->here, .address = slab->seen };
    if (!slab->here || !slab->isUsed || !give(&order)) { if (slab->here) x51UnmapShare(slab->here); free(slab->isUsed); *slab = (Slab){ .here = NULL }; return NULL; }
    nextSeen[isPrograms] += all;
    return slab;
}

static Block takeFrom(Slab *slab, uint32_t byteCount, uint32_t step) {
    uint32_t count = (byteCount + GRAIN - 1) / GRAIN, every = step / GRAIN ? step / GRAIN : 1;
    if (slab->grains - slab->usedGrains < count) return (Block){ .here = NULL };
    for (int turn = 0; turn < 2; turn++) {
        uint32_t start = turn ? 0 : (slab->next + every - 1) / every * every;
        while (start + count <= slab->grains) {
            uint32_t free = 0;
            while (free < count && !slab->isUsed[start + free]) free++;
            if (free < count) { start = (start + free + every) / every * every; continue; }
            memset(slab->isUsed + start, 1, count);
            slab->usedGrains += count;
            slab->next = start + count;
            return (Block){ slab->here + start * GRAIN, slab->seen + start * GRAIN, byteCount, (uint32_t)(slab - slabs) };
        }
    }
    return (Block){ .here = NULL };
}
static Block findBlock(uint32_t byteCount, uint32_t step, int isPrograms) {
    if (!byteCount || byteCount > 1u << 30) return (Block){ .here = NULL };
    for (int index = 0; index < SLABS; index++) if (slabs[index].here && slabs[index].isPrograms == isPrograms) { Block block = takeFrom(&slabs[index], byteCount, step); if (block.here) return block; }
    Slab *slab = makeSlab(byteCount > SLAB_BYTES - AGX_PAGE ? byteCount : SLAB_BYTES - AGX_PAGE, isPrograms);
    if (!slab && byteCount < SLAB_BYTES - AGX_PAGE) slab = makeSlab(byteCount, isPrograms);
    return slab ? takeFrom(slab, byteCount, step) : (Block){ .here = NULL };
}
static Block takeBlock(uint32_t byteCount, uint32_t step, int isPrograms) {
    Block block = findBlock(byteCount, step, isPrograms);
    if (!block.here && leavingCount && awaitAll()) block = findBlock(byteCount, step, isPrograms);
    return block;
}
static void freeBlock(Block block) {
    Slab *slab = &slabs[block.slab];
    uint32_t count = (block.byteCount + GRAIN - 1) / GRAIN;
    memset(slab->isUsed + (block.here - slab->here) / GRAIN, 0, count);
    slab->usedGrains -= count;
    if (slab->usedGrains || slab->grains * GRAIN <= SLAB_BYTES) return;        // the usual ones stay
    if (!give(&(AgxOrder){ .kind = AgxHide, .address = slab->seen })) return;
    x51UnmapShare(slab->here);
    free(slab->isUsed);
    *slab = (Slab){ .here = NULL };
}
static void giveBlock(Block *block) {
    if (block->here && !passState.isOpen && passState.done == passState.number) freeBlock(*block);
    else if (block->here) {
        if (leavingCount == leavingRoom) {
            int room = leavingRoom ? leavingRoom * 2 : 64;
            Leaving *grown = realloc(leaving, (size_t)room * sizeof *grown);
            if (!grown) return;         // then it stays
            leaving = grown;
            leavingRoom = room;
        }
        leaving[leavingCount++] = (Leaving){ *block, passState.number };
    }
    *block = (Block){ .here = NULL };
}

// Until that pass is done, and those before it. The one that is open is not run by this.
static int awaitPass(int number) {
    int given = passState.number - passState.isOpen, count = 0;
    if (number > given) number = given;
    if (number <= passState.done) return !hasFailed;
    if (!give(&(AgxOrder){ .kind = AgxAwait, .byteCount = (uint32_t)(given - number) })) { hasFailed = 1; return 0; }
    passState.done = number;
    for (int index = 0; index < leavingCount; index++) if (leaving[index].number <= number) freeBlock(leaving[index].block); else leaving[count++] = leaving[index];
    leavingCount = count;
    return 1;
}
static int awaitAll(void) { return awaitPass(passState.number); }

// MARK: - What there is

typedef struct {
    uint32_t name, format;
    int shape, width, height, depth, levels, samples, slices, usedIn, drawnIn, changes;       // drawnIn: the number of the last pass that draws in it. changes: how often something was drawn or put there; slices: or how deep it is; usedIn: the number of the last pass that looks at it
    AgxLayout layout, stencilLayout;
    Block block, stencils;
} Texture;
typedef struct PixelsVariant { AgxTarget targets[FACET_COLORS]; AgxSamples samples; AgxCode code; Block block; struct PixelsVariant *next; } PixelsVariant;
typedef struct CornersVariant { AgxAttribute attributes[FACET_ATTRIBUTES]; int hasPoints; AgxCode code; Block block; struct CornersVariant *next; } CornersVariant;
typedef struct {
    Shader shaders[2];                  // of corners, and of pixels
    int *links[2], linkCount, units[2][64];     // those that are the same everywhere come last
    uint8_t *flat;
    int inputs[FACET_ATTRIBUTES][4], isUsed[FACET_ATTRIBUTES], attributeCount;
    void *memory[2][5];
    PixelsVariant *pixels;
    CornersVariant *corners;
} Program;
enum { NoThing, TextureThing, BufferThing, ProgramThing, StateThing };
typedef struct { int kind, usedIn; union { Texture *texture; Program *program; Block buffer; FacetDrawCommand *state; }; } Named;
static Named *things;                   // by their names
static uint32_t thingRoom;
#define OWN_NAME (1u << 30)             // of the first of ownTextures, which no page knows
enum { OwnSource, OwnWindow, OwnOver, OwnJoined, OwnCount };
static Texture ownTextures[OwnCount];
#define ownTexture ownTextures[OwnSource]

static Named *thingOf(uint32_t name, int kind) { return name && name < thingRoom && things[name].kind == kind ? &things[name] : NULL; }
static Texture *textureOf(uint32_t name) { if (name >= OWN_NAME) return name - OWN_NAME < OwnCount ? &ownTextures[name - OWN_NAME] : NULL; Named *thing = thingOf(name, TextureThing); return thing ? thing->texture : NULL; }
static Named *placeFor(uint32_t name) {
    if (!name || name > 1u << 24) return NULL;
    if (name >= thingRoom) {
        uint32_t room = (name + 1024) * 3 / 2;
        Named *grown = realloc(things, room * sizeof *grown);
        if (!grown) return NULL;
        memset(grown + thingRoom, 0, (room - thingRoom) * sizeof *grown);
        things = grown;
        thingRoom = room;
    }
    return &things[name];
}

static uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }
static int smaller(int size, uint32_t level) { return size >> level ? size >> level : 1; }
static int isDepth(const Texture *texture) { return texture->format == FacetDepth || texture->format == FacetDepthStencil; }
static const struct { int texelBytes; enum GpuFormat format; enum HolderKind holds; int inside; } formats[] = {     // inside: in a tile
    [FacetBytes] = { 4, GpuBytes, HolderFloat, AgxBytes }, [FacetCurvedBytes] = { 4, GpuBytes, HolderFloat, AgxCurvedBytes }, [FacetFloats] = { 16, GpuWords, HolderFloat, AgxWords }, [FacetWholes] = { 16, GpuWords, HolderWhole, AgxWords },
    [FacetDepth] = { 4, GpuDepths, HolderFloat, 0 }, [FacetDepthStencil] = { 4, GpuDepths, HolderFloat, 0 }, [FacetHalves] = { 8, GpuHalves, HolderFloat, AgxHalves }
};

// MARK: - Passes

typedef struct { uint32_t name, slice, level; } Target;
typedef struct { Target colors[FACET_COLORS], depth; } Targets;
typedef struct { Target target; int what; uint32_t color[4]; float depth; uint32_t stencil; } Clear;    // of all of a picture, before the next pass; what: as in FacetClearCommand
#define CLEARS 64
static Clear clears[CLEARS];
static int clearCount;

#define LIST_BYTES (1u << 20)
#define DATA_BYTES (12u << 20)
#define PROGRAMS_BYTES (4u << 20)
#define CUTS 4096                       // different areas, and ways to move depths, in one pass
#define SETS 3                          // passes that can be made or under way at the same time
static struct { Block list, data, programs; int number; } sets[SETS], *set = sets;     // number: of the pass that had it last
static uint32_t *listEnd;
static AgxPiece data, programs;
static uint32_t (*cuts)[4], (*biases)[3];
static uint64_t cutsSeen, biasesSeen;
static struct { Targets targets; AgxTarget inside[FACET_COLORS]; int width, height, samples, colorCount, pixelBytes, drawCount, cutCount, biasCount; Clear clears[FACET_COLORS + 1]; } pass;

static int isSame(Target one, Target other) { return one.name == other.name && one.slice == other.slice && one.level == other.level; }
static int isUsedByPass(uint32_t name) {
    if (!passState.isOpen || !name) return 0;
    for (int which = 0; which < FACET_COLORS; which++) if (pass.targets.colors[which].name == name) return 1;
    return pass.targets.depth.name == name;
}

static int prepareTile(const AgxCode *code, int isEnd, uint64_t textures, uint64_t samplers, int textureCount, uint32_t *place, uint32_t *needs) { // place: as GpuPicture wants it
    AgxProgram program = { .code = code, .textures = textures, .samplers = samplers, .textureCount = textureCount };
    uint8_t *to = takeAgx(&programs, (uint32_t)code->byteCount, 128, &program.place);
    if (!to) return 0;
    memcpy(to, code->bytes, (size_t)code->byteCount);
    uint32_t *numbers = takeAgx(&data, (uint32_t)(code->firstNumber + code->numberCount) * 4 + 16, 64, &program.numbers);
    if (!numbers) return 0;
    memset(numbers, 0, (size_t)code->firstNumber * 4);
    for (int index = 0; index < code->numberCount; index++) {
        const GpuNumber *number = &code->numbers[index];
        numbers[code->firstNumber + index] = (int)number->kind == AgxClearColor ? pass.clears[number->value / 4].color[number->value % 4] : number->value;
    }
    uint64_t seen = putAgxTileProgram(&program, pass.pixelBytes, pass.samples, isEnd, &programs, needs);
    *place = (uint32_t)seen;            // the chip counts from AGX_PROGRAMS, whose lower half is 0
    return seen != 0;
}

static uint64_t aimAddress;             // where the window is in the pass that shows a canvas
static int runPass(void) {
    AgxOrder order = { .kind = AgxDrawLater, .picture = { .width = (uint32_t)pass.width, .height = (uint32_t)pass.height, .commands = set->list.seen, .scissors = cutsSeen, .depthBiases = biasesSeen, .shapeSettings = 0x202,
        .sampleSettings = pass.samples > 1 ? 0xEAA26E26 : 0x88, .tileSettings = agxTileSettings(pass.pixelBytes, pass.samples), .samples = (uint32_t)pass.samples } };      // the samples are where GlDraw.c has them
    GpuPicture *picture = &order.picture;
    uint64_t seen[4], *looks = takeAgx(&data, FACET_COLORS * 24, 64, &seen[0]), *all = takeAgx(&data, FACET_COLORS * 24, 64, &seen[1]), *aims = takeAgx(&data, FACET_COLORS * 24, 64, &seen[2]), *samplers = takeAgx(&data, (FACET_COLORS + 1) * 8, 64, &seen[3]);
    uint32_t loads = 0, there = 0;
    int loadCount = 0, count = 0;
    if (!samplers) return 0;
    for (int index = 0; index <= FACET_COLORS; index++) samplers[index] = AGX_TEXEL_SAMPLER;
    for (int which = 0; which < pass.colorCount; which++) {
        Target target = pass.targets.colors[which];
        const Texture *texture = textureOf(target.name);
        if (!texture) continue;
        uint64_t address = texture->block.seen + target.slice * texture->layout.stride, state[3];
        AgxLayout one = texture->layout;
        one.slices = 1;
        describeAgxTexture(&one, address, formats[texture->format].format, SamplerFlat, formats[texture->format].holds, texture->format == FacetCurvedBytes, (int)target.level, (int)target.level, state);
        memcpy(all + count * 3, state, sizeof state);
        if (!pass.clears[which].what) { memcpy(looks + loadCount++ * 3, state, sizeof state); loads |= 1u << which; }
        describeAgxTarget(&one, address, formats[texture->format].format, formats[texture->format].holds, 0, (int)target.level, aims + count++ * 3);     // the tile has made the curve already
        there |= 1u << which;
        if (!picture->color) { picture->color = address; picture->colorBytes = texture->layout.stride; }
    }
    AgxCode begins = agxTileBegin(pass.inside, FACET_COLORS, loads, pass.samples), resumes = agxTileBegin(pass.inside, FACET_COLORS, there, pass.samples), ends = agxTileEnd(pass.inside, FACET_COLORS, pass.samples);
    int isRight = !begins.problem && !resumes.problem && !ends.problem && prepareTile(&begins, 0, seen[0], seen[3], loadCount, &picture->begin, &picture->beginNeeds)
        && prepareTile(&resumes, 0, seen[1], seen[3], count, &picture->resume, &picture->resumeNeeds) && prepareTile(&ends, 1, seen[2], 0, count, &picture->end, &picture->endNeeds);
    freeAgxCode(&begins); freeAgxCode(&resumes); freeAgxCode(&ends);
    picture->pause = picture->end;
    picture->pauseNeeds = picture->endNeeds;
    const Texture *depth = textureOf(pass.targets.depth.name);
    if (depth) {
        Target target = pass.targets.depth;
        const Clear *cleared = &pass.clears[FACET_COLORS];
        picture->depth = depth->block.seen + placeOfAgxTexel(&depth->layout, (int)target.level, (int)target.slice, 0, 0);
        picture->depthSettings = 1u << 19 | (cleared->what & 2 ? 0 : 1u << 15);
        if (depth->format == FacetDepthStencil) { picture->stencil = depth->stencils.seen + placeOfAgxTexel(&depth->stencilLayout, (int)target.level, (int)target.slice, 0, 0); picture->depthSettings |= 1u << 18 | (cleared->what & 4 ? 0 : 1u << 14); }
        picture->depthClear = bitsOf(cleared->what & 2 ? cleared->depth : 1);
        picture->stencilClear = cleared->stencil & 255;
    }
    picture->mergeX = bitsOf(1.732051f / (float)pass.width);
    picture->mergeY = bitsOf(1.732051f / (float)pass.height);
    if (pass.targets.colors[0].name == OWN_NAME + OwnWindow) { order.memory = (uint64_t)(uintptr_t)ownHost->aim; order.address = aimAddress; order.byteCount = ((uint32_t)ownHost->aimBytes + AGX_PAGE - 1) & ~(AGX_PAGE - 1); }
    endAgxList(listEnd);
    return isRight && give(&order);
}

static void leavePass(void) { passState.isOpen = 0; passState.number--; }        // it was never run: the next has its number
static int endPass(void) {
    if (!passState.isOpen) return 1;
    int isDone = runPass();
    if (!isDone && (pass.targets.colors[0].name != OWN_NAME + OwnWindow || errno == EIO)) hasFailed = 1;      // a window may be in memory that cannot be shown
    if (isDone) passState.isOpen = 0; else leavePass();
    return isDone;
}

static Clear takeClear(Target target) {
    for (int index = 0; index < clearCount; index++) if (isSame(clears[index].target, target)) { Clear found = clears[index]; clears[index] = clears[--clearCount]; return found; }
    return (Clear){ .what = 0 };
}

static int layoutTile(const Targets *targets, AgxTarget inside[FACET_COLORS]) { // how many bytes a pixel has there; 0: too many
    int place = 0;
    memset(inside, 0, FACET_COLORS * sizeof *inside);
    for (int which = 0; which < FACET_COLORS; which++) {
        const Texture *texture = textureOf(targets->colors[which].name);
        if (!texture) continue;
        int bytes = formats[texture->format].texelBytes, step = bytes > 4 ? bytes : 4;
        place = (place + step - 1) / step * step;
        inside[which] = (AgxTarget){ .isThere = 1, .format = formats[texture->format].inside, .offset = place, .mask = 15 };
        place += bytes;
    }
    return place > 16 ? 0 : place > 8 ? 16 : 8;
}

static int beginPass(const Targets *targets) {
    if (passState.isOpen && memcmp(&pass.targets, targets, sizeof *targets) == 0) return 1;
    if (!endPass()) return 0;
    memset(&pass, 0, sizeof pass);
    pass.targets = *targets;
    pass.pixelBytes = layoutTile(targets, pass.inside);
    if (!pass.pixelBytes) return 0;
    set = &sets[(passState.number + 1) % SETS];
    if (!awaitPass(set->number)) return 0;
    set->number = passState.number + 1;
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = which < FACET_COLORS ? targets->colors[which] : targets->depth;
        Texture *texture = textureOf(target.name);
        if (!texture) continue;
        texture->drawnIn = passState.number + 1;
        texture->changes++;
        pass.samples = texture->samples;
        if (which < FACET_COLORS) pass.colorCount = which + 1;
        pass.width = smaller(texture->width, target.level);
        pass.height = smaller(texture->height, target.level);
        pass.clears[which] = takeClear(target);
    }
    data = (AgxPiece){ set->data.here, set->data.seen, 0, DATA_BYTES };
    programs = (AgxPiece){ set->programs.here, set->programs.seen, 0, PROGRAMS_BYTES };
    cuts = takeAgx(&data, CUTS * sizeof *cuts, 64, &cutsSeen);
    biases = takeAgx(&data, CUTS * sizeof *biases, 64, &biasesSeen);
    memset(biases[0], 0, sizeof biases[0]);
    pass.biasCount = 1;
    listEnd = beginAgxList((uint32_t *)(void *)set->list.here, &data);
    passState.isOpen = 1;
    passState.number++;
    return 1;
}

static void applyClear(Target target) {
    int isWaiting = 0;
    for (int index = 0; index < clearCount; index++) isWaiting |= isSame(clears[index].target, target);
    if (!isWaiting) return;
    Targets targets = { 0 };
    if (isDepth(textureOf(target.name))) targets.depth = target; else targets.colors[0] = target;
    beginPass(&targets);
    endPass();
}
static void applyClears(uint32_t name) { for (int index = 0; index < clearCount;) if (clears[index].target.name == name) { applyClear(clears[index].target); index = 0; } else index++; }

// MARK: - Textures

static void forgetTexture(uint32_t name) {
    Named *thing = thingOf(name, TextureThing);
    if (!thing) return;
    if (isUsedByPass(name)) endPass();
    for (int index = 0; index < clearCount;) if (clears[index].target.name == name) clears[index] = clears[--clearCount]; else index++;
    giveBlock(&thing->texture->block);
    giveBlock(&thing->texture->stencils);
    free(thing->texture);
    *thing = (Named){ .kind = NoThing };
}

static int makeTexture(const FacetTextureCommand *command) {
    forgetTexture(command->name);
    Named *thing = placeFor(command->name);
    if (!thing || thing->kind != NoThing || command->format < FacetBytes || command->format > FacetHalves || !command->width || !command->height || command->width > AGX_LARGEST || command->height > AGX_LARGEST || !command->levels || command->levels > LEVELS || (command->samples != 1 && (command->samples != 4 || command->shape != FacetFlat || command->levels != 1)) || command->shape > FacetLayers) return 0;
    Texture *made = calloc(1, sizeof *made);
    if (!made) return 0;
    int slices = command->shape == FacetCube ? 6 : command->shape == FacetFlat ? 1 : (int)command->depth;
    *made = (Texture){ .name = command->name, .format = command->format, .shape = (int)command->shape, .width = (int)command->width, .height = (int)command->height, .depth = (int)command->depth, .levels = (int)command->levels, .samples = (int)command->samples, .slices = slices };
    made->layout = layoutAgxTexture(made->width, made->height, slices, made->levels, formats[made->format].texelBytes * made->samples);
    made->layout.samples = made->samples;
    int isRight = slices > 0 && slices <= 2048 && (uint64_t)made->layout.stride * (uint64_t)slices < 1u << 30;
    if (isRight) { made->block = takeBlock(made->layout.bytes, AGX_PAGE, 0); isRight = made->block.here != NULL; }
    if (isRight && made->format == FacetDepthStencil) {
        made->stencilLayout = layoutAgxTexture(made->width, made->height, slices, made->levels, made->samples);
        made->stencilLayout.samples = made->samples;
        made->stencils = takeBlock(made->stencilLayout.bytes, AGX_PAGE, 0);
        isRight = made->stencils.here != NULL;
    }
    if (!isRight) { giveBlock(&made->block); free(made); return 0; }
    *thing = (Named){ .kind = TextureThing, .texture = made };
    return 1;
}

static uint16_t spread[128];            // the bits of a number with room for others between them

// A part of a row, between X51's order and the chip's.
static void moveRow(const AgxLayout *layout, uint8_t *there, uint32_t which, uint32_t slice, int x, int y, int count, uint8_t *here, int isTaken) {
    const AgxLevel *level = &layout->level[which];
    uint32_t bytes = (uint32_t)layout->texelBytes, wide = level->tileWidth, high = level->tileHeight, tileBytes = wide * high * bytes;
    uint8_t *row = there + level->offset + slice * layout->stride + ((uint32_t)y / high * level->acrossTiles) * tileBytes + ((uint32_t)spread[(uint32_t)y % high] << 1) * bytes;
    for (uint32_t at = (uint32_t)x, end = at + (uint32_t)count; at < end;) {
        uint32_t stop = (at / wide + 1) * wide < end ? (at / wide + 1) * wide : end, inside = at % wide;
        uint8_t *tile = row + at / wide * tileBytes;
        #define EACH(type) for (type *own = (type *)(void *)here, *gpu = (type *)(void *)tile; at < stop; at++, inside++, own++) if (isTaken) *own = gpu[spread[inside]]; else gpu[spread[inside]] = *own
        uint32_t some = stop - at;
        if (bytes == 4) EACH(uint32_t); else if (bytes == 8) EACH(uint64_t); else if (bytes == 1) EACH(uint8_t);
        else for (; at < stop; at++, inside++) { uint8_t *gpu = tile + (uint32_t)spread[inside] * bytes, *own = here + (at - (stop - some)) * bytes; if (isTaken) memcpy(own, gpu, bytes); else memcpy(gpu, own, bytes); }
        #undef EACH
        here += some * bytes;
    }
}

static int moveTexels(const FacetTexelsCommand *command, uint8_t *bytes, uint32_t room, int isTaken) {
    static uint16_t line[AGX_LARGEST * 16];         // halves of a row, of four samples
    Texture *texture = textureOf(command->name);
    if (!texture || command->level >= (uint32_t)texture->levels) return 0;
    int width = smaller(texture->width, command->level), height = smaller(texture->height, command->level), count = (int)command->rowCount, first = (int)command->firstRow, samples = texture->samples;
    int slices = texture->shape == FacetDeep ? smaller(texture->slices, command->level) : texture->slices, isHalf = texture->format == FacetHalves, ownBytes = isHalf ? 16 : formats[texture->format].texelBytes;
    size_t texels = (size_t)width * (size_t)count * (size_t)samples, own = texels * (size_t)ownBytes, stencils = texture->format == FacetDepthStencil ? texels : 0;
    if (command->slice >= (uint32_t)slices || count < 1 || first < 0 || first + count > height || own + stencils > room) return 0;
    Target target = { command->name, command->slice, command->level };
    if (!isTaken && first == 0 && count == height) takeClear(target); else applyClear(target);
    if ((isUsedByPass(command->name) || (!isTaken && texture->usedIn == passState.number)) && !endPass()) return 0;
    if (!isTaken) texture->changes++;
    if (!awaitPass(!isTaken && texture->usedIn > texture->drawnIn ? texture->usedIn : texture->drawnIn)) return 0;
    for (int part = 0; part < (stencils ? 2 : 1); part++) {
        const AgxLayout *layout = part ? &texture->stencilLayout : &texture->layout;
        uint8_t *there = part ? texture->stencils.here : texture->block.here, *here = bytes + (part ? own : 0);
        int size = part ? 1 : ownBytes;
        for (int row = 0; row < count; row++, here += (size_t)(width * samples * size)) {
            int isMade = isHalf && !part, numbers = width * samples * 4;
            uint8_t *to = isMade ? (uint8_t *)line : here;
            if (!isTaken && isMade) for (int index = 0; index < numbers; index++) { Word value; memcpy(&value, here + (size_t)index * 4, 4); line[index] = (uint16_t)floatToHalf(value.f); }
            moveRow(layout, there, command->level, command->slice, 0, first + row, width, to, isTaken);
            if (isTaken && isMade) for (int index = 0; index < numbers; index++) { Word value = { .f = halfToFloat(line[index]) }; memcpy(here + (size_t)index * 4, &value, 4); }
        }
    }
    return 1;
}

static uint32_t weakened(uint32_t pixel, int isWeakened) { // red first in memory; red, green and blue are as bright as they are seen
    uint32_t alpha = pixel >> 24, made = pixel & 0xFF000000;
    if (alpha == 255) return pixel;
    for (int shift = 0; shift < 24; shift += 8) { uint32_t part = pixel >> shift & 255; if (!isWeakened) part = (part * alpha + 127) / 255; made |= (part < alpha ? part : alpha) << shift; }     // it would be brighter than it can be
    return made;
}

static const Texture *joinPicture(uint32_t name);
static int takePicture(const FacetPictureCommand *command, uint8_t *bytes, uint32_t room) {
    const Texture *texture = textureOf(command->name);
    size_t row = (size_t)command->width * 4;
    // In another size it is made of what is fetched.
    if (!texture || texture->shape != FacetFlat || texture->format != FacetBytes || (int)command->width != texture->width || (int)command->height != texture->height || command->rowCount > command->height || command->firstRow > command->height - command->rowCount || row * command->rowCount > room) return 0;
    applyClears(command->name);
    if ((isUsedByPass(command->name) && !endPass()) || !(texture = joinPicture(command->name)) || !awaitPass(texture->drawnIn)) return 0;
    for (uint32_t line = 0; line < command->rowCount; line++) {
        uint32_t *to = (uint32_t *)(void *)(bytes + line * row);
        moveRow(&texture->layout, texture->block.here, 0, 0, 0, (int)(command->height - 1 - command->firstRow - line), texture->width, (uint8_t *)to, 1);
        for (int x = 0; x < texture->width; x++) { uint32_t pixel = command->hasAlpha ? weakened(to[x], (int)command->isWeakened) : to[x] | 0xFF000000; to[x] = (pixel & 0xFF00FF00) | (pixel & 255) << 16 | (pixel >> 16 & 255); }
    }
    return 1;
}

// MARK: - Buffers

static int putBuffer(const FacetBufferCommand *command, const uint8_t *bytes) {
    Named *thing = placeFor(command->name);
    if (!thing || !command->size || command->offset > command->size || command->byteCount > command->size - command->offset || (thing->kind != NoThing && thing->kind != BufferThing)) return 0;
    thing->kind = BufferThing;
    int isAll = !command->offset && command->byteCount == command->size, isUsed = thing->usedIn > passState.done;
    if (!thing->buffer.here || thing->buffer.byteCount != command->size || (isUsed && isAll)) { giveBlock(&thing->buffer); thing->buffer = takeBlock(command->size, GRAIN, 0); }     // something may still be drawn with what was there
    else if (isUsed && ((thing->usedIn == passState.number && !endPass()) || !awaitPass(thing->usedIn))) return 0;
    if (!thing->buffer.here) return 0;
    memcpy(thing->buffer.here + command->offset, bytes, command->byteCount);
    return 1;
}
static int takeBuffer(const FacetTakeBufferCommand *command, uint8_t *bytes) {
    const Named *thing = thingOf(command->name, BufferThing);
    if (!thing || !thing->buffer.here || command->offset > thing->buffer.byteCount || command->byteCount > thing->buffer.byteCount - command->offset) return 0;
    memcpy(bytes, thing->buffer.here + command->offset, command->byteCount);
    return 1;
}

// MARK: - Programs

static void freeProgram(Program *program) {
    for (PixelsVariant *one = program->pixels, *next; one; one = next) { next = one->next; freeAgxCode(&one->code); giveBlock(&one->block); free(one); }
    for (CornersVariant *one = program->corners, *next; one; one = next) { next = one->next; freeAgxCode(&one->code); giveBlock(&one->block); free(one); }
    for (int side = 0; side < 2; side++) for (int which = 0; which < 5; which++) free(program->memory[side][which]);
    free(program->shaders[1].outputRegisters);
    free(program->flat);
    free(program);
}

static void *copyOf(const void *bytes, size_t byteCount) { void *made = malloc(byteCount + 4); if (made && byteCount) memcpy(made, bytes, byteCount); return made; }
static int isInWork(int32_t place, size_t byteCount, uint32_t room) { return place >= 0 && byteCount <= room && (uint32_t)place <= room - byteCount; }

#define MOST_LINKS 64
static int readShaderOf(Program *program, int side, const FacetShader *from, const uint8_t *all, uint32_t room) {
    Shader *shader = &program->shaders[side];
    size_t looks = (size_t)from->lookCount * sizeof(FacetLook), tables = (size_t)(from->spreadCount * 2 + from->linkCount) * 4 + looks;
    if (from->lookCount > 64 || from->linkCount > MOST_LINKS || !isInWork(from->steps, (size_t)from->stepCount * sizeof(Step), room) || !isInWork(from->tables, tables, room) || !isInWork(from->constants, (size_t)from->constantCount * 4, room)) return 0;
    const int32_t *table = (const int32_t *)(const void *)(all + from->tables);
    void **memory = program->memory[side];
    uint16_t *pairs = memory[0] = malloc((size_t)from->spreadCount * sizeof shader->spread[0] + 4);
    TextureUse *uses = memory[1] = calloc((size_t)from->lookCount + 1, sizeof *uses);
    memory[2] = copyOf(all + from->steps, (size_t)from->stepCount * sizeof(Step));
    memory[3] = copyOf(all + from->constants, (size_t)from->constantCount * 4);
    memory[4] = copyOf(table + from->spreadCount * 2, (size_t)from->linkCount * 4);
    if (!pairs || !uses || !memory[2] || !memory[3] || !memory[4]) return 0;
    for (int index = 0; index < from->spreadCount * 2; index++) pairs[index] = (uint16_t)table[index];
    for (int index = 0; index < from->lookCount; index++) {
        FacetLook look;
        memcpy(&look, (const uint8_t *)(table + from->spreadCount * 2 + from->linkCount) + (size_t)index * sizeof look, sizeof look);
        uses[index] = (TextureUse){ .number = index, .shape = (enum SamplerShape)look.shape, .kind = (enum LookKind)look.kind, .isShadow = look.isShadow, .hasBias = look.hasBias, .isWhole = look.isWhole, .level = look.level };
        memcpy(uses[index].place, look.place, sizeof look.place); memcpy(uses[index].slopes, look.slopes, sizeof look.slopes);
        memcpy(uses[index].offset, look.offset, sizeof look.offset); memcpy(uses[index].to, look.to, sizeof look.to);
        program->units[side][index] = look.unit;
    }
    *shader = (Shader){ .isFragment = side, .isModern = 1, .uniformWords = from->uniformCount, .outputWords = FACET_COLORS * 4, .pointSize = from->pointSize, .depth = from->depth, .discarded = from->discarded, .isFront = from->isFront,
        .number = from->number, .instance = from->instance, .steps = memory[2], .stepCount = from->stepCount, .sameCount = from->sameCount, .beforeCount = from->sameCount - from->constantCount, .registerCount = from->registerCount,
        .sameStart = memory[3], .spread = memory[0], .spreadCount = from->spreadCount, .textures = uses, .textureCount = from->lookCount };
    for (int axis = 0; axis < 4; axis++) { shader->place[axis] = from->place[axis]; shader->fragPlace[axis] = from->fragPlace[axis]; }
    for (int axis = 0; axis < 2; axis++) shader->pointPlace[axis] = from->pointPlace[axis];
    program->links[side] = memory[4];
    program->linkCount = from->linkCount;
    return 1;
}

static int placeCode(const AgxCode *code, Block *block) {
    if (code->problem) return 0;
    *block = takeBlock((uint32_t)code->byteCount + 256, GRAIN, 1);        // it reads ahead
    if (block->here) memcpy(block->here, code->bytes, (size_t)code->byteCount);
    return block->here != NULL;
}
static PixelsVariant *pixelsFor(Program *program, const AgxTarget targets[FACET_COLORS], AgxSamples samples) { // NULL: it cannot be
    for (PixelsVariant *one = program->pixels; one; one = one->next) if (memcmp(one->targets, targets, sizeof one->targets) == 0 && memcmp(&one->samples, &samples, sizeof samples) == 0) return one->block.here ? one : NULL;
    PixelsVariant *made = calloc(1, sizeof *made);
    if (!made) return NULL;
    memcpy(made->targets, targets, sizeof made->targets);
    made->samples = samples;
    made->code = agxPixels(&program->shaders[1], program->links[1], program->flat, program->linkCount, targets, FACET_COLORS, samples);
    made->next = program->pixels;
    program->pixels = made;
    return placeCode(&made->code, &made->block) ? made : NULL;
}
static CornersVariant *cornersFor(Program *program, const AgxAttribute attributes[FACET_ATTRIBUTES], int hasPoints) {
    for (CornersVariant *one = program->corners; one; one = one->next) if (one->hasPoints == hasPoints && memcmp(one->attributes, attributes, sizeof one->attributes) == 0) return one->block.here ? one : NULL;
    CornersVariant *made = calloc(1, sizeof *made);
    if (!made) return NULL;
    memcpy(made->attributes, attributes, sizeof made->attributes);
    made->hasPoints = hasPoints;
    made->code = agxCorners(&program->shaders[0], attributes, program->attributeCount, program->links[0], program->linkCount, hasPoints);
    made->next = program->corners;
    program->corners = made;
    return placeCode(&made->code, &made->block) ? made : NULL;
}

static void sortLinks(Program *program) { // the chip wants those that are the same everywhere behind the others
    int links[2][MOST_LINKS], count = 0;
    uint8_t flat[MOST_LINKS];
    for (int isFlat = 0; isFlat < 2; isFlat++) for (int link = 0; link < program->linkCount; link++) if (program->flat[link] == isFlat) { links[0][count] = program->links[0][link]; links[1][count] = program->links[1][link]; flat[count++] = (uint8_t)isFlat; }
    for (int side = 0; side < 2 && count; side++) memcpy(program->links[side], links[side], (size_t)count * sizeof(int));
    memcpy(program->flat, flat, (size_t)count);
}

static int makeProgram(const FacetProgramCommand *command, const uint8_t *all, uint32_t room) {
    Named *thing = placeFor(command->name);
    Program *made = calloc(1, sizeof *made);
    if (!thing || thing->kind != NoThing || !made) { free(made); return 0; }
    made->flat = calloc(MOST_LINKS, 1);
    int isRight = made->flat && readShaderOf(made, 0, &command->shaders[0], all, room) && readShaderOf(made, 1, &command->shaders[1], all, room);
    if (isRight) {
        // Shader.c knows a pixel's colors by their number; here they are always as many.
        made->shaders[1].outputRegisters = copyOf(command->shaders[1].outputs, sizeof command->shaders[1].outputs);
        for (int link = 0; link < made->linkCount; link++) made->flat[link] = command->flat[link / 32] >> link % 32 & 1;
        sortLinks(made);
        AgxAttribute attributes[FACET_ATTRIBUTES];
        memset(attributes, 0, sizeof attributes);
        for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) for (int one = 0; one < 4; one++) {
            attributes[attribute].registers[one] = made->inputs[attribute][one] = command->inputs[attribute][one];
            attributes[attribute].type = GL_FLOAT; attributes[attribute].size = 4; attributes[attribute].stride = 16;
            if (command->inputs[attribute][one] >= 0) { made->isUsed[attribute] = 1; made->attributeCount = attribute + 1; }
        }
        // Whether it can be is seen now: else X51 draws with it by itself.
        const AgxTarget usual[FACET_COLORS] = { { .isThere = 1, .format = AgxBytes, .mask = 15 } };
        isRight = made->shaders[1].outputRegisters && pixelsFor(made, usual, (AgxSamples){ .count = 1 }) && cornersFor(made, attributes, 0);
    }
    if (!isRight) { freeProgram(made); return 0; }
    *thing = (Named){ .kind = ProgramThing, .program = made };
    return 1;
}

// MARK: - Drawing

static int isPacked(uint32_t type) { return type == GL_INT_2101010 || type == GL_UNSIGNED_INT_2101010; }
static uint32_t typeBytes(uint32_t type) { return type == GL_BYTE || type == GL_UNSIGNED_BYTE ? 1 : type == GL_SHORT || type == GL_UNSIGNED_SHORT || type == GL_HALF_FLOAT ? 2 : 4; }
static uint32_t attributeBytes(const FacetAttribute *own) { return typeBytes(own->type) * (isPacked(own->type) ? 1 : own->size); }
static Target targetOf(FacetTarget target) { return (Target){ target.name, target.slice, target.level }; }
static int isTarget(Target target, const Texture *texture) { return texture && target.level < (uint32_t)texture->levels && target.slice < (uint32_t)(texture->shape == FacetDeep ? smaller(texture->slices, target.level) : texture->slices); }
static int canLook(const FacetTexture *looked, const TextureUse *use) {
    const Texture *texture = textureOf(looked->name);
    int isSmooth = looked->magnified != GL_NEAREST || (looked->minimum != GL_NEAREST && looked->minimum != GL_NEAREST_MIPMAP_NEAREST);
    return !looked->name || (texture && (texture->samples == 1 || looked->name >= OWN_NAME) && texture->shape == (int)use->shape && looked->last < (uint32_t)texture->levels && looked->base <= looked->last && !(texture->format == FacetFloats && isSmooth && use->kind != LookTexel));
}

typedef struct { Targets targets; PixelsVariant *pixels; CornersVariant *corners; int width, height, isPartly, pixelBytes; } Plan;
// Whether it can be drawn. If not, X51 does it by itself.
static int makePlan(const FacetDrawCommand *command, Program *program, Plan *plan) {
    AgxTarget inside[FACET_COLORS];
    AgxAttribute attributes[FACET_ATTRIBUTES];
    AgxSamples samples = { 0 };
    memset(plan, 0, sizeof *plan);
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = targetOf(which < FACET_COLORS ? command->colors[which] : command->depth.name ? command->depth : command->stencil);
        const Texture *texture = textureOf(target.name);
        if (!target.name) continue;
        if (!isTarget(target, texture) || isDepth(texture) != (which == FACET_COLORS)) return 0;
        int width = smaller(texture->width, target.level), height = smaller(texture->height, target.level);
        if (plan->width && (plan->width != width || plan->height != height || samples.count != texture->samples)) return 0;
        samples.count = texture->samples;
        plan->width = width; plan->height = height;
        if (which < FACET_COLORS) plan->targets.colors[which] = target; else plan->targets.depth = target;
    }
    if (!plan->width || !(plan->pixelBytes = layoutTile(&plan->targets, inside))) return 0;
    if (command->depth.name && command->stencil.name && !isSame(targetOf(command->stencil), plan->targets.depth)) return 0;      // of two pictures
    for (int which = 0; which < FACET_COLORS; which++) if (inside[which].isThere) {
        AgxTarget *target = &inside[which];
        target->mask = (int)(command->colorMask >> which * 4 & 15);
        plan->isPartly |= target->mask != 15;
        if (!command->blends || !target->mask || textureOf(plan->targets.colors[which].name)->format == FacetWholes) continue;
        target->blends = 1;
        for (int part = 0; part < 2; part++) { target->equation[part] = (int)command->blendEquation[part]; target->from[part] = (int)command->blendFrom[part]; target->to[part] = (int)command->blendTo[part]; }
    }
    const Shader *pixel = &program->shaders[1];
    if ((pixel->pointPlace[0] >= 0 || pixel->pointPlace[1] >= 0) && command->mode != GL_POINTS) return 0;
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side].textureCount; index++) {
        const FacetTexture *looked = &command->textures[side][program->units[side][index]];
        if (!canLook(looked, &program->shaders[side].textures[index])) return 0;
        const Texture *texture = textureOf(looked->name);
        if (side && texture && texture->samples > 1) { samples.many |= 1u << index; if (isDepth(texture) || texture->format == FacetWholes) samples.first |= 1u << index; }
        for (int which = 0; which <= FACET_COLORS && looked->name; which++) if ((which < FACET_COLORS ? plan->targets.colors[which] : plan->targets.depth).name == looked->name) return 0;
    }
    memset(attributes, 0, sizeof attributes);
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) {
        const FacetAttribute *own = &command->attributes[attribute];
        AgxAttribute *to = &attributes[attribute];
        memcpy(to->registers, program->inputs[attribute], sizeof to->registers);
        if (!program->isUsed[attribute]) continue;
        if (!own->buffer) { to->type = GL_FLOAT; to->size = 4; continue; }          // the same everywhere, as bits
        const Named *buffer = thingOf(own->buffer, BufferThing);
        uint32_t bytes = typeBytes(own->type), size = attributeBytes(own);
        if (!buffer || !buffer->buffer.here || own->size < 1 || own->size > 4 || own->offset % bytes || own->stride % bytes || size > buffer->buffer.byteCount || own->offset > buffer->buffer.byteCount - size) return 0;
        *to = (AgxAttribute){ .type = (int)own->type, .size = (int)own->size, .isNormal = own->isNormal != 0, .isWhole = own->isWhole != 0, .stride = (int)own->stride, .divisor = (int)own->divisor };
        memcpy(to->registers, program->inputs[attribute], sizeof to->registers);
    }
    if (command->elements) {
        const Named *buffer = thingOf(command->elements, BufferThing);
        uint32_t bytes = typeBytes(command->elementType);
        if (!buffer || !buffer->buffer.here || command->elementOffset % bytes || command->elementOffset > buffer->buffer.byteCount || (uint64_t)command->count * bytes > buffer->buffer.byteCount - command->elementOffset) return 0;
    }
    samples.fades = command->fadesByAlpha && samples.count > 1;
    plan->pixels = pixelsFor(program, inside, samples);
    plan->corners = cornersFor(program, attributes, command->mode == GL_POINTS);
    return plan->pixels && plan->corners;
}

// What is looked at where there is no texture: black, not to be seen through; or a depth of 0.
static uint64_t emptyTexture(const TextureUse *use, uint64_t state[3]) {
    static Block block;
    enum GpuFormat format = use->isShadow ? GpuDepths : use->isWhole ? GpuWords : GpuBytes;
    AgxLayout layout = layoutAgxTexture(1, 1, use->shape == SamplerCube ? 6 : 1, 1, use->isWhole ? 16 : 4);
    uint32_t place = use->isShadow ? 6 * AGX_PAGE : use->isWhole ? 12 * AGX_PAGE : 0;
    if (!block.here) {
        block = takeBlock(18 * AGX_PAGE, AGX_PAGE, 0);
        if (!block.here) return 0;
        memset(block.here, 0, block.byteCount);
        for (uint32_t slice = 0; slice < 6; slice++) { *(uint32_t *)(void *)(block.here + slice * AGX_PAGE) = 0xFF000000; ((uint32_t *)(void *)(block.here + (12 + slice) * AGX_PAGE))[3] = 1; }
    }
    describeAgxTexture(&layout, block.seen + place, format, use->shape, use->isWhole ? HolderWhole : HolderFloat, 0, 0, 0, state);
    return 1;
}

// The numbers and textures of one of the two programs.
static int prepareSide(AgxProgram *to, const AgxCode *code, const Block *block, const FacetDrawCommand *command, const Program *program, int side, const uint32_t *uniforms, const uint32_t *same) {
    const Shader *shader = &program->shaders[side];
    *to = (AgxProgram){ .code = code, .place = block->seen, .textureCount = shader->textureCount };
    uint32_t *numbers = takeAgx(&data, (uint32_t)(code->firstNumber + code->numberCount) * 4 + 16, 64, &to->numbers);
    uint64_t *addresses = (uint64_t *)(void *)numbers, seen;
    if (!numbers) return 0;
    addresses[AgxNumbersPlace] = to->numbers + (uint32_t)code->firstNumber * 4;
    addresses[AgxUniformsPlace] = addresses[AgxMemoryPlace] = 0;
    if (code->readsUniforms) {
        void *all = takeAgx(&data, (uint32_t)shader->uniformWords * 4 + 16, 64, &addresses[AgxUniformsPlace]);
        if (!all) return 0;
        memcpy(all, uniforms, (size_t)shader->uniformWords * 4);
    }
    for (int attribute = 0; attribute < (side ? 0 : program->attributeCount); attribute++) {
        const FacetAttribute *own = &command->attributes[attribute];
        addresses[AgxAttributePlaces + attribute] = 0;
        if (!program->isUsed[attribute]) continue;
        if (own->buffer) addresses[AgxAttributePlaces + attribute] = thingOf(own->buffer, BufferThing)->buffer.seen + own->offset;
        else { void *fixed = takeAgx(&data, 16, 16, &addresses[AgxAttributePlaces + attribute]); if (!fixed) return 0; memcpy(fixed, own->fixed, 16); }
    }
    for (int index = 0; index < code->numberCount; index++) {
        uint32_t value = code->numbers[index].value, bits = 0;
        switch ((int)code->numbers[index].kind) {
        case GpuConstant: bits = value; break;
        case GpuSame: bits = same[value]; break;
        case GpuUniform: bits = uniforms[value]; break;
        case GpuScaleZ: bits = bitsOf(command->fromZero ? 1 : 0.5f); break;
        case GpuOffsetZ: bits = bitsOf(command->fromZero ? 0 : 0.5f); break;
        case AgxBlendColor: bits = bitsOf(command->blendColor[value]); break;
        case AgxLastCorner: {
            const FacetAttribute *own = &command->attributes[value];
            if (own->buffer) bits = own->stride ? (thingOf(own->buffer, BufferThing)->buffer.byteCount - own->offset - attributeBytes(own)) / own->stride : ~0u;
            break;
        }
        case GpuTextureSize: {
            const FacetTexture *looked = &command->textures[side][program->units[side][value >> 4]];
            const Texture *texture = textureOf(looked->name);
            if (texture) bits = (uint32_t)((value & 7) == 0 ? smaller(texture->width, looked->base) : (value & 7) == 1 ? smaller(texture->height, looked->base) : texture->shape == FacetDeep ? smaller(texture->slices, looked->base) : texture->slices);
            else bits = 1;
            break;
        }
        }
        numbers[code->firstNumber + index] = bits;
    }
    if (!shader->textureCount) return 1;
    uint64_t *states = takeAgx(&data, (uint32_t)shader->textureCount * 24, 64, &to->textures), *samplers = takeAgx(&data, (uint32_t)shader->textureCount * 8 + 8, 64, &seen);
    if (!states || !samplers) return 0;
    to->samplers = seen;
    *samplers++ = AGX_TEXEL_SAMPLER;
    for (int index = 0; index < shader->textureCount; index++) {
        const TextureUse *use = &shader->textures[index];
        const FacetTexture *looked = &command->textures[side][program->units[side][index]];
        Texture *texture = textureOf(looked->name);
        Looking looking = { .minimum = (int)looked->minimum, .magnified = (int)looked->magnified, .wrap = { (int)looked->wrap[0], (int)looked->wrap[1], (int)looked->wrap[2] }, .compares = use->isShadow, .compareFunction = (int)looked->compareFunction, .leastLevel = looked->leastLevel, .mostLevel = looked->mostLevel };
        if (texture) { texture->usedIn = passState.number; describeAgxTexture(&texture->layout, texture->block.seen, formats[texture->format].format, use->shape, formats[texture->format].holds, texture->format == FacetCurvedBytes, (int)looked->base, (int)looked->last, states + index * 3); }
        else if (!emptyTexture(use, states + index * 3)) return 0;
        if (!texture || (isDepth(texture) && !use->isShadow)) looking.minimum = looking.magnified = GL_NEAREST;
        samplers[index] = describeAgxSampler(&looking, use->shape);
    }
    return 1;
}

static int draw(const FacetDrawCommand *command, Program *program, const uint32_t *const uniforms[2], const uint32_t *const same[2]) {
    Plan plan;
    if (hasFailed || !makePlan(command, program, &plan)) return 0;
    // Nothing is drawn outside of the picture, the viewport, and what WebGL says.
    int area[4], isTriangles = command->mode >= GL_TRIANGLES;
    for (int axis = 0; axis < 2; axis++) {
        int start = command->viewport[axis], end = start + command->viewport[2 + axis], size = axis ? plan.height : plan.width;
        area[axis] = command->area[axis] > start ? command->area[axis] : start;
        area[2 + axis] = command->area[2 + axis] < end ? command->area[2 + axis] : end;
        if (area[axis] < 0) area[axis] = 0;
        if (area[2 + axis] > size) area[2 + axis] = size;
        if (area[axis] >= area[2 + axis]) return 1;
    }
    if (!command->count || !command->copies || (isTriangles && command->culls == GL_FRONT_AND_BACK)) return 1;
    // What it looks at has to be finished.
    uint32_t room = 65536;
    for (int side = 0; side < 2; side++) {
        room += (uint32_t)program->shaders[side].uniformWords * 4;
        for (int index = 0; index < program->shaders[side].textureCount; index++) {
            uint32_t name = command->textures[side][program->units[side][index]].name;
            applyClears(name);
            if (isUsedByPass(name) && !endPass()) return 0;
        }
    }
    if (room > DATA_BYTES / 2) return 0;
    if (passState.isOpen && (data.room - data.used < room || programs.room - programs.used < 65536 || (uint8_t *)listEnd - set->list.here > (ptrdiff_t)(LIST_BYTES - 1024) || pass.cutCount == CUTS || pass.biasCount == CUTS) && !endPass()) return 0;
    if (!beginPass(&plan.targets)) return 0;
    // Its rows go down, and ours up: what goes round one way here goes the other way there.
    AgxDrawing drawing = { .isFlat = program->flat, .width = (uint32_t)pass.width, .height = (uint32_t)pass.height, .cutsArea = 1, .mode = command->mode, .count = command->count, .first = command->first, .copies = command->copies, .samples = pass.samples, .pixelBytes = pass.pixelBytes, .isPartly = plan.isPartly,
        .hasPointSize = command->mode == GL_POINTS, .culls = !isTriangles ? 0 : command->culls == GL_FRONT ? 1 : command->culls == GL_BACK ? 2 : 0, .isFrontRight = command->front != GL_CW, .writesDepth = command->depth.name && command->depthFunction && command->writesDepth,
        .depthFunction = command->depth.name ? (int)command->depthFunction : 0, .hasStencil = command->hasStencil != 0, .seesColor = pass.colorCount > 0 };
    if (!prepareSide(&drawing.corners, &plan.corners->code, &plan.corners->block, command, program, 0, uniforms[0], same[0]) || !prepareSide(&drawing.pixels, &plan.pixels->code, &plan.pixels->block, command, program, 1, uniforms[1], same[1])) return 0;
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) if (program->isUsed[attribute] && command->attributes[attribute].buffer) thingOf(command->attributes[attribute].buffer, BufferThing)->usedIn = passState.number;
    for (int axis = 0; axis < 2; axis++) { drawing.viewport[2 + axis] = (float)command->viewport[2 + axis] / 2; drawing.viewport[axis] = (float)command->viewport[axis] + drawing.viewport[2 + axis]; }
    drawing.depthMiddle = command->depthRange[0];
    drawing.depthHalf = command->depthRange[1] - command->depthRange[0];
    const uint32_t cut[4] = { (uint32_t)area[2] | (uint32_t)area[0] << 16, (uint32_t)area[3] | (uint32_t)area[1] << 16, bitsOf(leastOf(command->depthRange[0], command->depthRange[1])), bitsOf(mostOf(command->depthRange[0], command->depthRange[1])) };
    if (!pass.cutCount || memcmp(cuts[pass.cutCount - 1], cut, sizeof cut) != 0) memcpy(cuts[pass.cutCount++], cut, sizeof cut);
    drawing.scissor = (uint32_t)pass.cutCount - 1;
    if (command->offsets && isTriangles) {
        const uint32_t bias[3] = { bitsOf(command->offsetUnits * 2), bitsOf(command->offsetFactor), 0 };
        if (memcmp(biases[pass.biasCount - 1], bias, sizeof bias) != 0) memcpy(biases[pass.biasCount++], bias, sizeof bias);
        drawing.bias = (uint32_t)pass.biasCount - 1;
        drawing.isBiased = 1;
    }
    for (int side = 0; side < 2; side++) { const FacetStencil *own = &command->stencils[side]; drawing.stencils[side] = (AgxStencil){ own->reference, own->reads, own->writes, own->function, own->fails, own->depthFails, own->passes }; }
    if (command->elements) {
        Named *buffer = thingOf(command->elements, BufferThing);
        drawing.elementBytes = typeBytes(command->elementType);
        drawing.elements = buffer->buffer.seen + command->elementOffset;
        drawing.elementsBytes = buffer->buffer.byteCount - command->elementOffset;
        drawing.breaks = command->breaks != 0;
        drawing.breakIndex = drawing.elementBytes == 1 ? 0xFF : drawing.elementBytes == 2 ? 0xFFFF : 0xFFFFFFFF;
        drawing.first = 0;
        buffer->usedIn = passState.number;
    }
    uint32_t *next = addAgxDrawing(listEnd, &drawing, &programs, &data);
    if (!next) return 0;
    listEnd = next;
    pass.drawCount++;
    return 1;
}

// MARK: - Clearing, and copies: triangles over all of a picture

static Program *ownProgram(const char *pixels) {
    static const char corners[] = "#version 300 es\nuniform highp float depth; void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, depth, 1.0); }";
    Program *program = calloc(1, sizeof *program);
    Shader *read[2] = { readShader(corners, CornerShader, 1), readShader(pixels, PixelShader, 1) };
    if (!program || read[0]->problem || read[1]->problem) { free(program); return NULL; }
    for (int side = 0; side < 2; side++) program->shaders[side] = *read[side];
    program->flat = calloc(MOST_LINKS, 1);
    memset(program->inputs, -1, sizeof program->inputs);
    return program;
}

static int drawWhole(FacetDrawCommand *command, Program *program, float depth, const uint32_t *pixelUniforms) {
    const uint32_t cornerUniforms[1] = { bitsOf(depth) }, *uniforms[2] = { cornerUniforms, pixelUniforms }, *same[2];
    Word *numbers[2];
    for (int side = 0; side < 2; side++) {
        const Shader *shader = &program->shaders[side];
        Word (*registers)[LANES] = calloc((size_t)shader->registerCount + 1, sizeof *registers);
        numbers[side] = calloc((size_t)shader->sameCount + 1, sizeof(Word));
        if (registers && numbers[side]) prepareShader(shader, (const Word *)(const void *)uniforms[side], numbers[side], registers);
        same[side] = (const uint32_t *)(const void *)numbers[side];
        free(registers);
    }
    command->mode = GL_TRIANGLES; command->count = 3; command->copies = 1; command->front = GL_CCW; command->depthRange[1] = 1;
    int isDone = numbers[0] && numbers[1] && draw(command, program, uniforms, same);
    free(numbers[0]);
    free(numbers[1]);
    return isDone;
}

static int clear(const FacetClearCommand *command) {
    static Program *made[2];
    static FacetDrawCommand drawn;
    Target target = targetOf(command->target);
    Texture *texture = textureOf(target.name);
    if (!isTarget(target, texture) || isDepth(texture) != ((command->what & 6) != 0)) return 0;
    int width = smaller(texture->width, target.level), height = smaller(texture->height, target.level), area[4], isWhole = texture->format == FacetWholes;
    memcpy(area, command->area, sizeof area);
    if (area[0] < 0) area[0] = 0;
    if (area[1] < 0) area[1] = 0;
    if (area[2] > width) area[2] = width;
    if (area[3] > height) area[3] = height;
    if (area[0] >= area[2] || area[1] >= area[3]) return 1;
    float depth = command->depth > 0 ? command->depth < 1 ? command->depth : 1 : 0;
    if (area[0] || area[1] || area[2] != width || area[3] != height || (command->what & 1 && (command->mask & 15) != 15) || (command->what & 4 && (command->stencilMask & 255) != 255)) {
        if (!made[isWhole]) made[isWhole] = ownProgram(isWhole ? "#version 300 es\nuniform highp ivec4 c; layout(location = 0) out highp ivec4 o; void main() { o = c; }" : "#version 300 es\nuniform highp vec4 c; layout(location = 0) out highp vec4 o; void main() { o = c; }");
        if (!made[isWhole]) return 0;
        memset(&drawn, 0, sizeof drawn);
        drawn.viewport[2] = width; drawn.viewport[3] = height;
        memcpy(drawn.area, area, sizeof drawn.area);
        if (command->what & 1) { drawn.colors[0] = command->target; drawn.colorMask = command->mask & 15; }
        else {
            drawn.depth = command->target;
            drawn.depthFunction = command->what & 2 ? GL_ALWAYS : 0;
            drawn.writesDepth = 1;
            if (command->what & 4 && texture->format == FacetDepthStencil) {
                drawn.hasStencil = 1;
                for (int side = 0; side < 2; side++) drawn.stencils[side] = (FacetStencil){ GL_ALWAYS, command->stencil & 255, 255, command->stencilMask & 255, GL_REPLACE, GL_REPLACE, GL_REPLACE };
            }
        }
        return drawWhole(&drawn, made[isWhole], depth * 2 - 1, command->color);
    }
    if (isUsedByPass(target.name) && !endPass()) return 0;
    if (texture->usedIn == passState.number && !endPass()) return 0;
    if (clearCount == CLEARS) applyClear(clears[0].target);
    Clear one = takeClear(target);
    one.target = target;
    one.what |= (int)command->what;
    if (command->what & 1) memcpy(one.color, command->color, sizeof one.color);
    if (command->what & 2) one.depth = depth;
    if (command->what & 4) one.stencil = command->stencil & 255;
    clears[clearCount++] = one;
    return 1;
}

#define COPY_KINDS 9                    // colors, whole numbers and depths, by enum FacetHow
static int copyPicture(const FacetCopyCommand *command) {
    static Program *made[COPY_KINDS];
    static FacetDrawCommand drawn;
    static const char start[] = "#version 300 es\nprecision highp float; precision highp int; uniform highp %s from; uniform vec4 way; uniform ivec4 how;\n#define FOUR %s\n%s\n%s at(ivec2 p) { return texelFetch(from, clamp(p, ivec2(0), how.xy - 1), 0); }\nvoid main() { %s c; %s %s }";
    static const char *const ways[] = { "c = at(ivec2(way.xy + gl_FragCoord.xy * way.zw));",
        "vec2 p = way.xy + gl_FragCoord.xy * way.zw - 0.5, f = floor(p); ivec2 q = ivec2(f); f = p - f; c = mix(mix(at(q), at(q + ivec2(1, 0)), f.x), mix(at(q + ivec2(0, 1)), at(q + 1), f.x), f.y);",
        "ivec2 q = ivec2(gl_FragCoord.xy) * 2; c = (at(q) + at(q + ivec2(1, 0)) + at(q + ivec2(0, 1)) + at(q + 1)) * 0.25;" };
    Target from = targetOf(command->from), to = targetOf(command->to);
    Texture *source = textureOf(from.name), *aim = textureOf(to.name);
    if (from.name >= OWN_NAME || (to.name >= OWN_NAME && to.name != OWN_NAME + OwnJoined) || !isTarget(from, source) || !isTarget(to, aim) || isSame(from, to) || isDepth(source) != isDepth(aim) || (source->format == FacetWholes) != (aim->format == FacetWholes) || command->how > FacetHalved || (source->format == FacetWholes && command->how != FacetNearest)) return 0;
    int holds = isDepth(source) ? 2 : source->format == FacetWholes, kind = holds * 3 + (int)command->how, width = smaller(aim->width, to.level), height = smaller(aim->height, to.level);
    if (!made[kind]) {
        char pixels[1400];
        const char *type = holds == 1 ? "ivec4" : "vec4";
        snprintf(pixels, sizeof pixels, start, holds == 1 ? "isampler2D" : "sampler2D", type, holds == 2 ? "" : holds ? "out ivec4 o;" : "out vec4 o;", type, type, ways[command->how],
            holds == 2 ? "gl_FragDepth = c.r;" : "o = FOUR(c.r, how.z > 1 ? c.g : FOUR(0).x, how.z > 2 ? c.b : FOUR(0).x, how.z > 3 ? c.a : FOUR(1).x);");
        if (!(made[kind] = ownProgram(pixels))) return 0;
    }
    applyClears(from.name);
    if (!command->area[0] && !command->area[1] && command->area[2] == width && command->area[3] == height && aim->format != FacetDepthStencil) takeClear(to);
    if ((isUsedByPass(from.name) || (aim->usedIn == passState.number && !isUsedByPass(to.name))) && !endPass()) return 0;
    if (passState.isOpen && !isUsedByPass(to.name) && !endPass()) return 0;
    ownTexture = *source;               // that side or layer alone
    ownTexture.name = OWN_NAME;
    ownTexture.shape = FacetFlat;
    ownTexture.slices = ownTexture.layout.slices = 1;
    ownTexture.block.seen += from.slice * ownTexture.layout.stride;
    uint32_t words[16] = { 0 };
    const uint32_t values[2][4] = { { bitsOf(command->start[0]), bitsOf(command->start[1]), bitsOf(command->step[0]), bitsOf(command->step[1]) }, { (uint32_t)smaller(source->width, from.level), (uint32_t)smaller(source->height, from.level), command->channels, 0 } };
    if (made[kind]->shaders[1].uniformWords > 16) return 0;
    for (const ShaderField *field = made[kind]->shaders[1].uniforms; field; field = field->next) for (int which = 0; which < 2; which++) if (strcmp(field->name, which ? "how" : "way") == 0) memcpy(words + field->slot, values[which], 16);
    memset(&drawn, 0, sizeof drawn);
    drawn.viewport[2] = width; drawn.viewport[3] = height;
    memcpy(drawn.area, command->area, sizeof drawn.area);
    if (holds == 2) { drawn.depth = command->to; drawn.depthFunction = GL_ALWAYS; drawn.writesDepth = 1; } else { drawn.colors[0] = command->to; drawn.colorMask = 15; }
    drawn.textures[1][0] = (FacetTexture){ .name = OWN_NAME, .minimum = GL_NEAREST, .magnified = GL_NEAREST, .wrap = { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE }, .base = from.level, .last = from.level };
    // Until the pass is run ownTexture may be another one, and the source something else.
    return drawWhole(&drawn, made[kind], 0, words) && endPass();
}

// The same picture with one sample a pixel, for showing it; NULL: there is no room. Nothing is drawn into it any more.
static const Texture *joinPicture(uint32_t name) {
    static uint32_t joined;
    static int changes;
    const Texture *texture = textureOf(name);
    Texture *made = &ownTextures[OwnJoined];
    if (!texture || texture->samples == 1) return texture;
    if (joined == name && changes == texture->changes) return made;
    joined = 0;
    if (!made->block.here || made->width != texture->width || made->height != texture->height) {
        giveBlock(&made->block);
        *made = (Texture){ .name = OWN_NAME + OwnJoined, .format = FacetBytes, .shape = FacetFlat, .width = texture->width, .height = texture->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1, .layout = layoutAgxTexture(texture->width, texture->height, 1, 1, 4) };
        made->block = takeBlock(made->layout.bytes, AGX_PAGE, 0);
        if (!made->block.here) return NULL;
    }
    const FacetCopyCommand command = { .from = { name, 0, 0 }, .to = { made->name, 0, 0 }, .area = { 0, 0, texture->width, texture->height }, .step = { 1, 1 }, .how = FacetNearest, .channels = 4 };
    if (!copyPicture(&command)) return NULL;
    joined = name;
    changes = texture->changes;
    return made;
}

// MARK: - A canvas on what is behind it, as the pixels of a window: alpha, red, green, blue in memory

static uint32_t overOf(uint32_t above, uint32_t below) { // both with alpha in the first byte, weakened by it
    uint32_t rest = 255 - (above & 255), made = 0;
    for (int shift = 0; shift < 32; shift += 8) { uint32_t part = (above >> shift & 255) + ((below >> shift & 255) * rest + 127) / 255; made |= (part < 255 ? part : 255) << shift; }
    return made;
}

// What is above canvases, 0xAARRGGBB: X51 paints it where it can be read right away.
static int overWidth, overHeight;
static Block overBlock;
static uint8_t *makeOver(size_t byteCount) {
    giveBlock(&overBlock);
    overWidth = overHeight = 0;
    if (byteCount <= 1u << 30) overBlock = takeBlock((uint32_t)byteCount, GRAIN, 0);
    if (overBlock.here) memset(overBlock.here, 0, byteCount);
    return ((CardHost *)ownHost)->over = overBlock.here;
}
static int putOver(int width, int height, const int part[4]) { (void)part; overWidth = width; overHeight = height; return 1; }
static const uint32_t *overPixels(const FacetCanvasCommand *command) {
    uint32_t column = command->overPlace & 0xFFFF, row = command->overPlace >> 16;
    if (column + command->width > (uint32_t)overWidth || row + command->height > (uint32_t)overHeight) return NULL;
    return (const uint32_t *)(const void *)ownHost->over + (size_t)row * (size_t)overWidth + column;
}

enum { ShowsStretched = 1, ShowsGround = 2, ShowsOver = 4 };
static Program *showingProgram(int kind) {
    static Program *made[8];
    static const char pixels[] = "#version 300 es\n#define STRETCHED %s\n#define GROUND %s\n#define OVER %s\nprecision highp float; precision highp int; uniform highp sampler2D canvas, ground, over; uniform ivec4 places, clip, how, above; uniform vec4 plain; out vec4 o;\n"
        "void main() { ivec2 at = ivec2(gl_FragCoord.xy) - ivec2(above.w, 0), p = at + places.xy; vec3 color = GROUND ? texelFetch(ground, at + places.zw, 0).gba : plain.rgb;\n"
        "if (at.x >= clip.x && at.y >= clip.y && at.x < clip.z && at.y < clip.w && p.x >= 0 && p.y >= 0 && p.x < how.x && p.y < how.y) { p.y = how.y - 1 - p.y;\n"
        "vec4 own = STRETCHED ? texture(canvas, (vec2(p) + 0.5) / vec2(how.xy)) : texelFetch(canvas, p, 0);\n"
        "if ((how.z & 1) == 0) own.a = 1.0; if ((how.z & 2) == 0) own.rgb *= own.a; own.rgb = min(own.rgb, vec3(own.a)); color = own.rgb + color * (1.0 - own.a); }\n"     // it would be brighter than it can be
        "if (OVER) { vec4 more = texelFetch(over, at + above.yz, 0); color = more.bgr + color * (1.0 - more.a); } o = vec4(1.0, color); }";
    static char text[sizeof pixels + 16];
    if (made[kind]) return made[kind];
    snprintf(text, sizeof text, pixels, kind & ShowsStretched ? "true" : "false", kind & ShowsGround ? "true" : "false", kind & ShowsOver ? "true" : "false");
    Program *program = ownProgram(text);
    if (!program) return NULL;
    for (const ShaderField *field = program->shaders[1].uniforms; field; field = field->next) for (int index = 0; index < program->shaders[1].textureCount; index++)
        if (program->shaders[1].textures[index].slot == field->slot) program->units[1][index] = strcmp(field->name, "ground") == 0 ? 1 : strcmp(field->name, "over") == 0 ? 2 : 0;
    return made[kind] = program;
}

// By the chip, straight into the memory of the window. 0: it has to be done here.
#define ROW_STEP 128u                   // bytes: where the chip begins to write
static int lateNumber;                  // the pass that shows a canvas which nobody has waited for
static int awaitCanvas(void) { int number = lateNumber; lateNumber = 0; return number && awaitPass(number); }
// Scripts are done with it: the chip can begin while the page paints what is above it.
static void beginCanvas(uint32_t name) { applyClears(name); if (isUsedByPass(name)) endPass(); }

static int showByChip(const FacetCanvasCommand *command, const Texture *canvas) {
    static FacetDrawCommand drawn;
    uint32_t rowBytes = command->rowPixels * 4, before = command->place % ROW_STEP / 4;       // so many pixels at the left stay as they are
    int isStretched = (int)command->shownWidth != canvas->width || (int)command->shownHeight != canvas->height, isOver = command->overRow != 0;
    if (!command->isAim || command->place % 4 || rowBytes % 16 || before + command->width > AGX_LARGEST || before + command->width > command->rowPixels || (isOver && (!overPixels(command) || overWidth % 4))) return 0;
    Program *program = showingProgram((isStretched ? ShowsStretched : 0) | (command->ground ? ShowsGround : 0) | (isOver ? ShowsOver : 0));
    if (!program || program->shaders[1].uniformWords > 32 || !endPass()) return 0;
    static uint32_t aimTurn;
    aimAddress = AGX_AIM + aimTurn++ % AGX_AIMS * AGX_AIM_STEP;
    ownTextures[OwnWindow] = (Texture){ .name = OWN_NAME + OwnWindow, .format = FacetBytes, .width = (int)(before + command->width), .height = (int)command->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1,
        .layout = { .width = (int)(before + command->width), .height = (int)command->height, .slices = 1, .levels = 1, .texelBytes = 4, .rowBytes = rowBytes, .stride = rowBytes * command->height, .bytes = rowBytes * command->height }, .block = { .seen = aimAddress + command->place - before * 4 } };
    if (isOver) ownTextures[OwnOver] = (Texture){ .name = OWN_NAME + OwnOver, .format = FacetBytes, .width = overWidth, .height = overHeight, .depth = 1, .levels = 1, .samples = 1, .slices = 1,
        .layout = { .width = overWidth, .height = overHeight, .slices = 1, .levels = 1, .texelBytes = 4, .rowBytes = (uint32_t)overWidth * 4 }, .block = overBlock };
    const uint32_t color = command->groundColor;
    const int32_t numbers[5][4] = { { command->canvasPlace[0], command->canvasPlace[1], command->groundPlace[0], command->groundPlace[1] }, { command->clip[0], command->clip[1], command->clip[2], command->clip[3] },
        { (int32_t)command->shownWidth, (int32_t)command->shownHeight, (command->hasAlpha != 0) | (command->isWeakened != 0) << 1, 0 }, { 0, (int32_t)(command->overPlace & 0xFFFF), (int32_t)(command->overPlace >> 16), (int32_t)before },
        { (int32_t)bitsOf((float)(color >> 16 & 255) / 255), (int32_t)bitsOf((float)(color >> 8 & 255) / 255), (int32_t)bitsOf((float)(color & 255) / 255), 0 } };
    static const char *const names[5] = { "places", "clip", "how", "above", "plain" };
    uint32_t words[32] = { 0 };
    for (const ShaderField *field = program->shaders[1].uniforms; field; field = field->next) for (int which = 0; which < 5; which++) if (strcmp(field->name, names[which]) == 0) memcpy(words + field->slot, numbers[which], 16);
    memset(&drawn, 0, sizeof drawn);
    drawn.viewport[2] = drawn.area[2] = (int32_t)(before + command->width); drawn.viewport[3] = drawn.area[3] = (int32_t)command->height;
    drawn.area[0] = (int32_t)before;
    drawn.colors[0].name = OWN_NAME + OwnWindow;
    drawn.colorMask = 15;
    for (uint32_t unit = 0; unit < 3; unit++) drawn.textures[1][unit] = (FacetTexture){ .name = unit == 2 ? isOver ? OWN_NAME + OwnOver : 0 : unit ? command->ground : canvas->name, .minimum = GL_NEAREST, .magnified = GL_NEAREST, .wrap = { GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE, GL_CLAMP_TO_EDGE } };
    if (isStretched) drawn.textures[1][0].minimum = drawn.textures[1][0].magnified = GL_LINEAR;
    Targets targets = { .colors = { { OWN_NAME + OwnWindow, 0, 0 } } };
    if (!beginPass(&targets)) return 0;
    pass.clears[0].what = before == 0;          // else what is there is brought first, or all is drawn anew
    if (!drawWhole(&drawn, program, 0, words)) { leavePass(); return 0; }
    if (!endPass()) return 0;
    lateNumber = passState.number;
    return ownHost->showsLater || awaitPass(lateNumber);
}

static int showCanvas(const FacetCanvasCommand *command) {
    static uint32_t line[AGX_LARGEST], behind[AGX_LARGEST];
    const Texture *canvas = textureOf(command->name), *ground = textureOf(command->ground);
    int width = (int)command->width, height = (int)command->height, isSeenThrough = command->hasAlpha != 0;
    uint64_t byteCount = (uint64_t)command->rowPixels * 4 * (command->height - 1) + command->width * 4;
    // In another size it is made of what is fetched.
    if (!canvas || canvas->format != FacetBytes || canvas->shape != FacetFlat) return 0;
    int isStretched = (int)command->shownWidth != canvas->width || (int)command->shownHeight != canvas->height;
    if (isStretched && ((int)command->shownWidth < canvas->width || (int)command->shownHeight < canvas->height || (command->hasAlpha && !command->isWeakened))) return 0;
    if (width < 1 || height < 1 || width > (int)AGX_LARGEST || height > (int)AGX_LARGEST || command->rowPixels < command->width || command->rowPixels > AGX_LARGEST) return 0;
    if (command->ground && (!ground || ground->format != FacetBytes || ground->shape != FacetFlat || ground->samples != 1 || command->groundPlace[0] < 0 || command->groundPlace[1] < 0 || command->groundPlace[0] + width > ground->width || command->groundPlace[1] + height > ground->height)) return 0;
    if (command->isAim ? !ownHost->aim || command->place > ownHost->aimBytes || byteCount > ownHost->aimBytes - command->place : !isInWork((int32_t)command->place, (size_t)byteCount, FACET_LONGEST_WORK)) return 0;
    applyClears(command->name);
    applyClears(command->ground);
    if ((isUsedByPass(command->name) || isUsedByPass(command->ground)) && !endPass()) return 0;
    if (!(canvas = joinPicture(command->name))) return 0;
    if (showByChip(command, canvas)) return 1;
    if (isStretched || !awaitAll()) return 0;
    int left = -command->canvasPlace[0] > command->clip[0] ? -command->canvasPlace[0] : command->clip[0], right = canvas->width - command->canvasPlace[0] < command->clip[2] ? canvas->width - command->canvasPlace[0] : command->clip[2];
    if (left < 0) left = 0;
    if (right > width) right = width;
    uint32_t color = command->groundColor, plain = 0xFF | (color >> 16 & 255) << 8 | (color >> 8 & 255) << 16 | (color & 255) << 24;
    const uint32_t *over = command->overRow && ownHost->over ? overPixels(command) : NULL;
    if (command->overRow && !over) return 0;
    for (int y = 0; y < height; y++) {
        uint32_t *to = (uint32_t *)(void *)((command->isAim ? ownHost->aim : work) + command->place) + (size_t)y * command->rowPixels;
        int row = y + command->canvasPlace[1], isThere = y >= command->clip[1] && y < command->clip[3] && row >= 0 && row < canvas->height && left < right;
        if (!isThere || isSeenThrough || left > 0 || right < width) {
            if (ground) moveRow(&ground->layout, ground->block.here, 0, 0, command->groundPlace[0], y + command->groundPlace[1], width, (uint8_t *)behind, 1);
            else for (int x = 0; x < width; x++) behind[x] = plain;
        }
        if (isThere) {
            moveRow(&canvas->layout, canvas->block.here, 0, 0, left + command->canvasPlace[0], canvas->height - 1 - row, right - left, (uint8_t *)(line + left), 1);
            if (!isSeenThrough) for (int x = left; x < right; x++) line[x] = line[x] << 8 | 0xFF;
            else for (int x = left; x < right; x++) { uint32_t own = weakened(line[x], (int)command->isWeakened); line[x] = overOf(own << 8 | own >> 24, behind[x]); }
            memcpy(line, behind, left > 0 ? (size_t)left * 4 : 0);
            if (right < width) memcpy(line + right, behind + right, (size_t)(width - right) * 4);
        }
        const uint32_t *made = isThere ? line : behind;
        if (!over) { memcpy(to, made, (size_t)width * 4); continue; }
        for (int x = 0; x < width; x++) {
            uint32_t above = over[x];
            to[x] = above ? overOf(above >> 24 | (above >> 16 & 255) << 8 | (above >> 8 & 255) << 16 | above << 24, made[x]) : made[x];
        }
        over += overWidth;
    }
    return 1;
}

// MARK: - The commands

#define WORK_BYTES FACET_LONGEST_WORK

static int makeState(const FacetStateCommand *command);
static int drawState(const FacetDrawStateCommand *own);
static FacetTargetsCommand setTargets;       // what the next prepared draws go into
static int perform(uint32_t kind, const void *bytes, uint32_t byteCount) { // 0: X51 does it by itself
    #define IS(type) (byteCount == sizeof(type))
    switch (kind) {
    case FacetMakeTexture: return IS(FacetTextureCommand) && makeTexture(bytes);
    case FacetForgetTexture: if (IS(FacetForgetCommand)) forgetTexture(((const FacetForgetCommand *)bytes)->name); return 1;
    case FacetPutTexels: case FacetTakeTexels: {
        const FacetTexelsCommand *command = bytes;
        return IS(FacetTexelsCommand) && command->place < WORK_BYTES && moveTexels(command, work + command->place, WORK_BYTES - command->place, kind == FacetTakeTexels);
    }
    case FacetPutBuffer: {
        const FacetBufferCommand *command = bytes;
        return IS(FacetBufferCommand) && isInWork((int32_t)command->place, command->byteCount, WORK_BYTES) && putBuffer(command, work + command->place);
    }
    case FacetTakeBuffer: {
        const FacetTakeBufferCommand *command = bytes;
        return IS(FacetTakeBufferCommand) && isInWork((int32_t)command->place, command->byteCount, WORK_BYTES) && takeBuffer(command, work + command->place);
    }
    case FacetForgetBuffer: {
        Named *thing = IS(FacetForgetCommand) ? thingOf(((const FacetForgetCommand *)bytes)->name, BufferThing) : NULL;
        if (thing) { giveBlock(&thing->buffer); *thing = (Named){ .kind = NoThing }; }
        return 1;
    }
    case FacetMakeProgram: return IS(FacetProgramCommand) && makeProgram(bytes, work, WORK_BYTES);
    case FacetForgetProgram: {
        Named *thing = IS(FacetForgetCommand) ? thingOf(((const FacetForgetCommand *)bytes)->name, ProgramThing) : NULL;
        if (thing) { freeProgram(thing->program); *thing = (Named){ .kind = NoThing }; }
        return 1;
    }
    case FacetClear: return IS(FacetClearCommand) && clear(bytes);
    case FacetDraw: {
        const FacetDrawCommand *command = bytes;
        Named *thing = IS(FacetDrawCommand) ? thingOf(command->program, ProgramThing) : NULL;
        if (!thing) return 0;
        const uint32_t *uniforms[2], *same[2];
        for (int side = 0; side < 2; side++) {
            const Shader *shader = &thing->program->shaders[side];
            if (!isInWork((int32_t)command->uniforms[side], (size_t)shader->uniformWords * 4, WORK_BYTES) || !isInWork((int32_t)command->same[side], (size_t)shader->sameCount * 4, WORK_BYTES)) return 0;
            uniforms[side] = (const uint32_t *)(const void *)(work + command->uniforms[side]);
            same[side] = (const uint32_t *)(const void *)(work + command->same[side]);
        }
        return draw(command, thing->program, uniforms, same);
    }
    case FacetTakePicture: {
        const FacetPictureCommand *command = bytes;
        return IS(FacetPictureCommand) && command->place < WORK_BYTES && takePicture(command, work + command->place, WORK_BYTES - command->place);
    }
    case FacetCopy: return IS(FacetCopyCommand) && copyPicture(bytes);
    case FacetUnwanted: return 1;
    case FacetShowCanvas: return IS(FacetCanvasCommand) && showCanvas(bytes);
    case FacetMakeState: return IS(FacetStateCommand) && makeState(bytes);
    case FacetForgetState: {
        Named *thing = IS(FacetForgetCommand) ? thingOf(((const FacetForgetCommand *)bytes)->name, StateThing) : NULL;
        if (thing) { free(thing->state); *thing = (Named){ .kind = NoThing }; }
        return 1;
    }
    case FacetSetTargets: if (!IS(FacetTargetsCommand)) return 0; setTargets = *(const FacetTargetsCommand *)bytes; return 1;
    case FacetDrawState: return IS(FacetDrawStateCommand) && drawState(bytes);
    default: return 0;
    }
    #undef IS
}

static int makeState(const FacetStateCommand *command) {
    Named *thing = placeFor(command->name);
    if (!thing || (thing->kind != NoThing && thing->kind != StateThing)) return 0;
    if (thing->kind == NoThing) *thing = (Named){ .kind = StateThing, .state = malloc(sizeof command->draw) };
    if (!thing->state) { *thing = (Named){ .kind = NoThing }; return 0; }
    *thing->state = command->draw;
    return 1;
}

static int drawState(const FacetDrawStateCommand *own) {
    static FacetDrawCommand made;
    const Named *thing = thingOf(own->state, StateThing);
    if (!thing) return 0;
    made = *thing->state;
    made.count = own->count; made.first = own->first; made.copies = own->copies; made.elements = own->elements; made.elementOffset = own->elementOffset; made.elementType = own->elementType;
    memcpy(made.uniforms, own->uniforms, sizeof made.uniforms); memcpy(made.same, own->same, sizeof made.same);
    memcpy(made.colors, setTargets.colors, sizeof made.colors); made.depth = setTargets.depth; made.stencil = setTargets.stencil;
    memcpy(made.viewport, setTargets.viewport, sizeof made.viewport); memcpy(made.area, own->area, sizeof made.area);
    if (!made.stencil.name) made.hasStencil = 0;
    for (int index = 0; index < FACET_ATTRIBUTES; index++) {
        FacetAttribute *attribute = &made.attributes[index];
        if (!attribute->buffer) continue;
        if (attribute->buffer > FACET_STREAMS || !own->streams[attribute->buffer - 1]) return 0;
        attribute->offset += own->offsets[attribute->buffer - 1];
        attribute->buffer = own->streams[attribute->buffer - 1];
    }
    for (int side = 0; side < 2; side++) for (int unit = 0; unit < FACET_TEXTURES; unit++) {
        FacetTexture *looked = &made.textures[side][unit];
        if (!looked->name) continue;
        looked->name = looked->name <= FACET_SLOTS ? own->textures[looked->name - 1] : 0;
        const Texture *texture = textureOf(looked->name);
        if (looked->last == FACET_ALL_LEVELS) looked->last = texture ? (uint32_t)texture->levels - 1 : 0;
    }
    return perform(FacetDraw, &made, sizeof made);
}

static int runCommands(uint32_t byteCount, uint32_t commandBytes) {
    int isDone = 1;
    (void)byteCount;
    for (uint32_t place = 0; place + 8 <= commandBytes;) {
        const uint32_t *head = (const uint32_t *)(const void *)(work + place);
        uint32_t size = head[1] * 4;
        if (size < 8 || size > commandBytes - place) return 0;
        if (!perform(head[0], head, size)) isDone = 0;
        place += size;
    }
    return isDone && !hasFailed;
}

static int canDraw(const void *bytes) {
    const FacetDrawCommand *command = bytes;
    Named *thing = thingOf(command->program, ProgramThing);
    Plan plan;
    return thing && !hasFailed && makePlan(command, thing->program, &plan);
}

int openAgx(CardHost *host) {
    for (int index = 0; index < AGX_CONTEXTS && file < 0; index++) {
        char path[16] = "/dev/agx0";
        path[8] = (char)('0' + index);
        file = open(path, O_RDWR | O_CLOEXEC);
        if (file < 0 && errno != EBUSY) return 0;
    }
    if (file < 0) return 0;
    for (uint32_t index = 0; index < 128; index++) for (uint32_t bit = 0; bit < 7; bit++) spread[index] |= (uint16_t)((index >> bit & 1) << 2 * bit);
    work = calloc(1, WORK_BYTES);
    int isRight = work != NULL;
    for (int index = 0; index < SETS && isRight; index++) {
        sets[index].list = takeBlock(LIST_BYTES, AGX_PAGE, 0);
        sets[index].data = takeBlock(DATA_BYTES, AGX_PAGE, 0);
        sets[index].programs = takeBlock(PROGRAMS_BYTES, AGX_PAGE, 1);
        isRight = sets[index].list.here && sets[index].data.here && sets[index].programs.here;
    }
    if (!isRight) { close(file); file = -1; free(work); return 0; }
    ownHost = host;
    *host = (CardHost){ .aim = host->aim, .aimBytes = host->aimBytes, .memory = work, .size = WORK_BYTES, .open = host->open, .run = runCommands, .forget = host->forget, .isDirect = 1, .canCopy = 1, .awaitCanvas = awaitCanvas, .beginCanvas = beginCanvas, .makeOver = makeOver, .putOver = putOver, .canDraw = canDraw, .moveRows = host->moveRows, .name = "X51, Apple M1" };
    return 1;
}
