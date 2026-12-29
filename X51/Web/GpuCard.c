// Facet's commands (Facet.h), which GlCard.c writes, for the VideoCore VII of the Raspberry Pi 5: this program makes the
// lists of commands for the GPU itself, and Gpu/gpu.c runs them. What is drawn into the same pictures is one pass: a list
// that sorts all its shapes into tiles, and one that draws tile after tile. A pass is only run when somebody wants to
// see what it made, or when there is no room for more of it.
//
// Rows of pictures begin at the bottom, as WebGL has them. Which bits of a command mean what is known from Mesa's
// description of the hardware (src/broadcom, MIT licence).
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Gl.h"
#include "Facet.h"
#include "Gpu.h"
#include "X51.h"
#include "GpuCode.h"
#include "GpuTexture.h"

// MARK: - The GPU's memory

// It comes in slabs. Each is a share, which this program and the GPU both see: what is made for the GPU is made where it
// looks for it. Only if there can be no share is a slab memory of the driver, which takes and gives copies.

typedef struct { uint32_t address, byteCount; } Block;      // address 0: there is none; it is all in one slab
#define PAGES (GPU_MEMORY_END / GPU_PAGE)
#define PIECES (GPU_MEMORY_END / GPU_PIECE)
#define PIECE_PAGES (GPU_PIECE / GPU_PAGE)
#define EMPTY_PIECES 128                // that are kept for the next who wants some
#define SLABS 160
#define SLAB_PIECES 64u                 // at least; the more there are, the larger: a program can have only so many shares

typedef struct { uint8_t *here; uint32_t piece, pieceCount, usedPages; } Slab;     // pieceCount 0: there is none; here: NULL if it is the driver's

static int file = -1, hasFailed;
static uint8_t *work;                   // the commands, and what belongs to them
static struct { Slab slabs[SLABS]; uint8_t isUsed[PAGES], slabOf[PIECES]; uint32_t emptyPieces; int slabCount; } memory;       // slabOf: 1 more than its number
static uint32_t written[GPU_SETTLES][2];        // what the GPU may not see yet
static int writtenCount;
typedef struct { Block block; int number; } Leaving;        // number: of the last pass then
static Leaving *leaving;                // those that what is not drawn yet may still look into
static int leavingCount, leavingRoom;
static int isDrawing(void);
static const CardHost *ownHost;         // it knows where a window is
static int isAhead;                     // orders were given that nobody has waited for: what they look at must stay as it is
static void allIsDone(void);
static int heldCount(void);
static int lastPass(void);

static uint32_t runCount;               // how often something was drawn

static int give(const GpuOrder *order) {
    int isDone = !hasFailed && write(file, order, sizeof *order) == sizeof *order;
    if (order->kind == GpuRun || order->kind == GpuRunLater) runCount++;
    if (order->kind == GpuRunLater) isAhead = 1; else if (isAhead) { isAhead = 0; allIsDone(); }
    return isDone;
}
static uint32_t lateAim, lateBytes;      // where a canvas is on its way to; 0: none
static int awaitCanvas(void) {
    if (!lateBytes) return 0;
    GpuOrder order = { .kind = GpuAwait, .aim = lateAim, .aimBytes = lateBytes };
    lateBytes = 0;
    if (hasFailed || write(file, &order, sizeof order) != sizeof order) hasFailed = 1;      // others are still ahead
    return 1;
}
static int waitForAll(void) { return !isAhead || give(&(GpuOrder){ .kind = GpuSettle }); }

static int settleWritten(void) {
    GpuOrder order = { .kind = GpuSettle };
    memcpy(order.settles, written, (size_t)writtenCount * sizeof written[0]);
    writtenCount = 0;
    return give(&order);
}
static int noteWritten(uint32_t address, uint32_t byteCount) {
    if (!byteCount) return 1;
    uint32_t *last = writtenCount ? written[writtenCount - 1] : NULL;
    if (last && address >= last[0] && address <= last[0] + last[1]) {
        if (address + byteCount > last[0] + last[1]) last[1] = address + byteCount - last[0];
        return 1;
    }
    if (writtenCount == GPU_SETTLES && !settleWritten()) return 0;
    written[writtenCount][0] = address;
    written[writtenCount++][1] = byteCount;
    return 1;
}

// Where this program has that memory; NULL: it is the driver's.
static uint8_t *hereOf(uint32_t address) {
    const Slab *slab = &memory.slabs[memory.slabOf[address / GPU_PIECE] - 1];
    return slab->here ? slab->here + (address - slab->piece * GPU_PIECE) : NULL;
}
// The same, with what the GPU has made there.
static uint8_t *lookAt(uint32_t address, uint32_t byteCount) {
    uint8_t *here = hereOf(address);
    return here && give(&(GpuOrder){ .kind = GpuSettle, .settles = { { address, byteCount } } }) ? here : NULL;
}

static int movePart(uint32_t kind, uint32_t address, void *bytes, uint32_t byteCount) {
    GpuOrder order = { .kind = kind, .address = address, .byteCount = byteCount };
    if (!byteCount) return 1;
    if (!give(&order)) return 0;
    for (uint32_t done = 0; done < byteCount;) {
        ssize_t count = kind == GpuPut ? write(file, (uint8_t *)bytes + done, byteCount - done) : read(file, (uint8_t *)bytes + done, byteCount - done);
        if (count <= 0) return 0;
        done += (uint32_t)count;
    }
    return 1;
}
static int isDraft(uint32_t address);
static int putMemory(uint32_t address, const void *bytes, uint32_t byteCount, int isFresh) { // isFresh: nothing that is still drawn can look at it
    uint8_t *here = hereOf(address);
    if (!isFresh && !isDraft(address) && !waitForAll()) return 0;
    if (!here) return movePart(GpuPut, address, (void *)(uintptr_t)bytes, byteCount);
    if (here != bytes) memcpy(here, bytes, byteCount);
    return noteWritten(address, byteCount);
}
static int takeMemory(uint32_t address, void *bytes, uint32_t byteCount) {
    if (!hereOf(address)) return movePart(GpuTake, address, bytes, byteCount);
    const uint8_t *here = lookAt(address, byteCount);
    if (here) memcpy(bytes, here, byteCount);
    return here != NULL;
}

static void giveSlab(Slab *slab) {
    give(&(GpuOrder){ .kind = GpuGiveBack, .address = slab->piece * GPU_PIECE, .byteCount = slab->pieceCount * GPU_PIECE });
    if (slab->here) x51UnmapShare(slab->here);
    memset(memory.slabOf + slab->piece, 0, slab->pieceCount);
    memory.slabCount--;
    *slab = (Slab){ .pieceCount = 0 };
}

static Slab *makeSlab(uint32_t pieceCount) {
    uint32_t number = 0, piece = 1, free = 0;       // address 0 means nothing to the GPU
    while (number < SLABS && memory.slabs[number].pieceCount) number++;
    for (; piece < PIECES && free < pieceCount; piece++) free = memory.slabOf[piece] ? 0 : free + 1;
    if (number == SLABS || free < pieceCount) return NULL;
    Slab made = { .piece = piece - pieceCount, .pieceCount = pieceCount };
    uint32_t byteCount = pieceCount * GPU_PIECE, share;
    GpuOrder order = { .kind = GpuShow, .address = made.piece * GPU_PIECE, .byteCount = byteCount };
    made.here = x51CreateShare(byteCount, X51ShareMain, &share);
    if (made.here) {
        for (uint32_t byte = 0; byte < byteCount; byte += GPU_PAGE) *(volatile uint8_t *)(made.here + byte) = 0;       // so that all of its pages are there
        order.aim = (uint32_t)(uintptr_t)made.here;
        if (!give(&order)) { x51UnmapShare(made.here); made.here = NULL; }
    }
    if (!made.here) {
        order.kind = GpuKeep;
        if (!give(&order)) { order.kind = GpuGiveBack; give(&order); return NULL; }        // some of it may have been there
    }
    memset(memory.slabOf + made.piece, (int)number + 1, pieceCount);
    memory.slabs[number] = made;
    memory.slabCount++;
    memory.emptyPieces += pieceCount;
    return &memory.slabs[number];
}

static void freePages(Block block) {
    uint32_t first = block.address / GPU_PAGE, count = (block.byteCount + GPU_PAGE - 1) / GPU_PAGE;
    Slab *slab = &memory.slabs[memory.slabOf[first / PIECE_PAGES] - 1];
    memset(memory.isUsed + first, 0, count);
    slab->usedPages -= count;
    if (slab->usedPages) return;
    memory.emptyPieces += slab->pieceCount;
    if (memory.emptyPieces <= EMPTY_PIECES) return;
    for (int number = 0; number < SLABS; number++) if (memory.slabs[number].pieceCount && !memory.slabs[number].usedPages) giveSlab(&memory.slabs[number]);
    memory.emptyPieces = 0;
}

static Block takeFrom(Slab *slab, uint32_t byteCount) {
    uint32_t count = (byteCount + GPU_PAGE - 1) / GPU_PAGE, page = slab->piece * PIECE_PAGES, end = page + slab->pieceCount * PIECE_PAGES, free = 0;
    if (slab->pieceCount * PIECE_PAGES - slab->usedPages < count) return (Block){ 0, 0 };
    for (; page < end && free < count; page++) free = memory.isUsed[page] ? 0 : free + 1;
    if (free < count) return (Block){ 0, 0 };
    if (!slab->usedPages) memory.emptyPieces -= slab->pieceCount;
    slab->usedPages += count;
    memset(memory.isUsed + page - count, 1, count);
    return (Block){ (page - count) * GPU_PAGE, byteCount };
}

static Block takeBlock(uint32_t byteCount) {
    if (!byteCount || byteCount > GPU_MEMORY_END - GPU_PIECE) return (Block){ 0, 0 };
    for (int number = 0; number < SLABS; number++) {
        Block block = takeFrom(&memory.slabs[number], byteCount);
        if (block.address) return block;
    }
    uint32_t wanted = (byteCount + GPU_PIECE - 1) / GPU_PIECE, usual = SLAB_PIECES << (memory.slabCount < 16 ? 0 : memory.slabCount < 32 ? 1 : 2);
    Slab *slab = wanted < usual ? makeSlab(usual) : NULL;
    if (!slab) slab = makeSlab(wanted);
    return slab ? takeFrom(slab, byteCount) : (Block){ 0, 0 };
}

static void giveBlock(Block *block) {
    if (!block->address) return;
    if (!isDrawing() && !isAhead && !heldCount()) freePages(*block);
    else {
        if (leavingCount == leavingRoom) {
            int room = leavingRoom ? leavingRoom * 2 : 64;
            Leaving *grown = realloc(leaving, (size_t)room * sizeof *grown);
            if (!grown) return;         // then it stays
            leaving = grown;
            leavingRoom = room;
        }
        leaving[leavingCount++] = (Leaving){ *block, lastPass() };
    }
    *block = (Block){ 0, 0 };
}

// MARK: - What there is

typedef struct {
    uint32_t name, format;
    int shape, width, height, depth, levels, samples, slices, lookedIn;     // lookedIn: the number of the last pass that looks at it
    GpuLayout layout, stencilLayout;
    Block block, stencils;
    // Of several samples: all of each pixel together, when it was shown. isJoined: that is as new; hasLost: and the samples are not there any more.
    GpuLayout joinedLayout;
    Block joined;
    int isJoined, hasLost, drawnIn;     // drawnIn: the number of the last pass that draws in it
    int isBlended;                      // what is behind the canvas is in `joined` already
    int isApart;                        // the last time it was shown something was above it, so it went to the window by a pass of its own
    int plainRows;                      // in so many, from the first on, the program has put the same color everywhere, those four bytes:
    uint8_t plain[4];
    int isUnread, idle, isHeld;         // nobody has looked at it since it was drawn; how often it was cleared like that, one time after the other; it is in one of `holds`
} Texture;

typedef struct Variant { uint64_t kind; GpuCode codes[3]; uint32_t addresses[3]; Block block; const char *problem; struct Variant *next; } Variant;      // for pixels, corners, and corners when they are sorted
typedef struct {
    Shader shaders[2];                  // of corners, and of pixels
    int *links[2], linkCount, units[2][64];
    uint8_t *flat;
    int inputs[FACET_ATTRIBUTES][4], isUsed[FACET_ATTRIBUTES];
    void *memory[2][5];
    Variant *variants;
    int32_t captured[FACET_CAPTURED_WORDS];      // what goes into buffers of the one that captures
    int capturedCount;
    GpuCode kernel;                     // of one that calculates,
    Block kernelBlock;                  // and where it is
} Program;

// Whether something is seen of what is drawn: words the GPU counts in, which begin with 0 and are used once each. They have to lie so: 16 beside
// each other, and then the next at the next 1024 bytes.
#define COUNTS_OF_BLOCK (GPU_PIECE / 1024 * 16)
typedef struct { Block block; int used, liveCount; uint32_t lookedAt; } CountBlock;     // liveCount: that somebody may still ask for; lookedAt: runCount when the processor last had them from the GPU

enum { NoThing, TextureThing, BufferThing, ProgramThing, CountThing, StateThing };
typedef struct { int kind, madeIn; union { Texture *texture; Program *program; Block buffer; struct { CountBlock *counts; uint32_t place; }; FacetDrawCommand *state; }; } Named;      // madeIn: the number of the last pass that captured something into it, or counted in it
static Named *things;                   // by their names
static uint32_t thingRoom;

static Named *thingOf(uint32_t name, int kind) { return name && name < thingRoom && things[name].kind == kind ? &things[name] : NULL; }
#define OWN_NAMES (1u << 30)            // of textures no page knows: ownTextures
enum { ShownTexture, SamplesTexture, SourceTexture, JoinedTexture, OverTexture, CaptureTexture, OwnCount };
static Texture *ownTextures[OwnCount];
static Texture *textureOf(uint32_t name) { if (name >= OWN_NAMES) return name - OWN_NAMES < OwnCount ? ownTextures[name - OWN_NAMES] : NULL; Named *thing = thingOf(name, TextureThing); return thing ? thing->texture : NULL; }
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

// MARK: - Lists of commands: a byte that says which, and then numbers of so many bits

#define SORT_ROOM (1u << 20)            // for the commands that sort,
#define DRAFT_ROOM (5u << 20)           // and what they look at
static uint8_t *draft;                  // what the GPU finds at draftBlock: that itself, or a copy
static uint8_t *draftHere[2];
static Block drafts[2];                 // one after the other: what is held stays in one for a while
static int draftTurn;
static Block draftBlock, tileBlocks[2], stateBlocks[2], pictureBlock, asideBlock;       // tiles and states: of one pass and the next in turn, so that one is sorted while the other is drawn
#define tileBlock tileBlocks[pass.number & 1]
#define stateBlock stateBlocks[pass.number & 1]
static uint32_t sortStart, sortEnd, dataStart = SORT_ROOM, dataEnd = SORT_ROOM;      // of the pass that is made now; before it is what the GPU may still be at
static int isDraft(uint32_t address) { return address >= draftBlock.address && address - draftBlock.address < DRAFT_ROOM; }
static void nextDraft(void) { sortStart = sortEnd = (sortEnd + 255) / 256 * 256; dataStart = dataEnd = (dataEnd + 255) / 256 * 256; }
static void dropDraft(void) { sortEnd = sortStart; dataEnd = dataStart; }
static int oldestHeld(void);
static int isDraftHeld(int turn);
static void allIsDone(void) { // the GPU has nothing to do any more
    if (isDrawing()) return;
    if (sortEnd == sortStart && dataEnd == dataStart && !isDraftHeld(!draftTurn)) {
        draftTurn = !draftTurn;
        draftBlock = drafts[draftTurn];
        draft = draftHere[draftTurn];
        sortStart = sortEnd = 0;
        dataStart = dataEnd = SORT_ROOM;
    }
    int count = 0, oldest = oldestHeld();
    for (int index = 0; index < leavingCount && !isAhead; index++) if (leaving[index].number >= oldest) leaving[count++] = leaving[index]; else freePages(leaving[index].block);
    if (!isAhead) leavingCount = count;
}
static uint8_t *command;
static uint32_t *listEnd;

static void begin(uint32_t code, uint32_t byteCount) { command = draft + *listEnd; memset(command, 0, byteCount); command[0] = (uint8_t)code; *listEnd += byteCount; }
static void bits(uint32_t first, uint32_t width, uint32_t value) {
    uint8_t *to = command + 1 + first / 8;
    if (first % 8 == 0 && width % 8 == 0) { memcpy(to, &value, width / 8); return; }
    for (uint32_t bit = 0; bit < width; bit++) if (value >> bit & 1) command[1 + (first + bit) / 8] |= (uint8_t)(1u << (first + bit) % 8);
}
static uint32_t bitsOf(float value) { Word word; word.f = value; return word.u; }
static void number(uint32_t first, float value) { bits(first, 32, bitsOf(value)); }

static uint32_t takeData(uint32_t byteCount, uint32_t step) { // room for it was made
    uint32_t place = (dataEnd + step - 1) / step * step;
    dataEnd = place + byteCount;
    return place;
}
static uint32_t addressOf(uint32_t place) { return draftBlock.address + place; }
static uint32_t putData(const void *bytes, uint32_t byteCount, uint32_t step) { uint32_t place = takeData(byteCount, step); memcpy(draft + place, bytes, byteCount); return addressOf(place); }

// MARK: - Passes

#define PASS_INPUTS 96
typedef struct { uint32_t name, slice, level; } Target;
typedef struct { Target colors[FACET_COLORS], depth, stencil; } Targets;      // stencil: only if that is another picture than depth
typedef struct { Target target; int what; uint32_t color[4]; float depth; uint32_t stencil; } Clear;    // of all of a picture; what: as in FacetClearCommand
#define CLEARS 64
static Clear clears[CLEARS];            // those that are done when a pass begins
static int clearCount;

enum Early { AnyDepth, NearerDepth, FartherDepth, LateDepth };
static struct {
    uint32_t inputs[PASS_INPUTS];       // the names of what is looked at; one more than there is room for: it is not known
    int inputCount;
    int needsEarlier;                   // its corners look at what was drawn just before
    int drops;                          // which of the targets need not be kept, the lowest bit is the first color's
    int early;                          // enum Early: which way depths go in it, so that what is behind them needs no program; Late: both ways
    uint32_t counting;                  // the count what is drawn is for, 0: none
    int hasCounts;
    int isOpen, number, drawCount, width, height, samples, tileWidth, tileHeight, colorCount;
    Targets targets;
    Clear clears[FACET_COLORS + 1];     // what of them is cleared, instead of loaded
} pass;
static int isDrawing(void) { return pass.isOpen; }
static int lastPass(void) { return pass.number; }

// What is drawn into samples and depths is often only looked at joined, or not at all, and then cleared. After it was so a few times, that is
// not written to memory any more; but the lists are kept, and if somebody looks for once, or something is changed that was drawn with, they
// are done again to have it.
#define HOLDS 6
#define PATIENCE 3                      // times
typedef struct { GpuOrder order; Target targets[FACET_COLORS + 1]; int number, turn, count, inputCount; uint32_t inputs[PASS_INPUTS]; } Held;      // count: of targets that are missing; 0: it is free
static Held holds[HOLDS];
static int heldCount(void) { int count = 0; for (int index = 0; index < HOLDS; index++) count += holds[index].count != 0; return count; }
static int oldestHeld(void) { int oldest = INT32_MAX; for (int index = 0; index < HOLDS; index++) if (holds[index].count && holds[index].number < oldest) oldest = holds[index].number; return oldest; }
static int isDraftHeld(int turn) { for (int index = 0; index < HOLDS; index++) if (holds[index].count && holds[index].turn == turn) return 1; return 0; }

static int endPass(int isPictureWanted);
static void noteInput(uint32_t name) {
    if (!name || name >= OWN_NAMES || pass.inputCount > PASS_INPUTS) return;
    for (int index = 0; index < pass.inputCount; index++) if (pass.inputs[index] == name) return;
    if (pass.inputCount < PASS_INPUTS) pass.inputs[pass.inputCount] = name;
    pass.inputCount++;
}
static int drawHeld(Held *held) {
    if (!held->count) return 1;
    if (pass.isOpen && !endPass(0)) return 0;
    for (int which = 0; which <= FACET_COLORS; which++) {
        Texture *texture = textureOf(held->targets[which].name);
        if (texture) { texture->isHeld = 0; texture->idle = -30; }     // it is not tried again soon
    }
    held->count = 0;
    return give(&held->order);
}
static int drawAllHeld(void) { for (int index = 0; index < HOLDS; index++) if (!drawHeld(&holds[index])) return 0; return 1; }
static int beforeChange(uint32_t name) { // of a texture or a buffer
    for (int index = 0; index < HOLDS; index++) if (holds[index].count) for (int input = 0; input < holds[index].inputCount; input++) if (holds[index].inputs[input] == name) { if (!drawHeld(&holds[index])) return 0; break; }
    return 1;
}
static void leaveHeld(uint32_t name) { // nobody will look at it
    Texture *texture = textureOf(name);
    if (!texture || !texture->isHeld) return;
    texture->isHeld = 0;
    for (int index = 0; index < HOLDS; index++) if (holds[index].count) for (int which = 0; which <= FACET_COLORS; which++) if (holds[index].targets[which].name == name) { holds[index].targets[which].name = 0; holds[index].count--; }
}
static int beforeLook(uint32_t name) {
    Texture *texture = textureOf(name);
    if (!texture) return 1;
    if (texture->isUnread || texture->isHeld) texture->idle = 0;
    texture->isUnread = 0;
    if (texture->isHeld) for (int index = 0; index < HOLDS; index++) if (holds[index].count) for (int which = 0; which <= FACET_COLORS; which++) if (holds[index].targets[which].name == name) return drawHeld(&holds[index]);
    return 1;
}

static int isSame(Target one, Target other) { return one.name == other.name && one.slice == other.slice && one.level == other.level; }
static int isDepth(const Texture *texture) { return texture->format == FacetDepth || texture->format == FacetDepthStencil; }
static int smaller(int size, uint32_t level) { return size >> level ? size >> level : 1; }

static const struct { int texelBytes; enum GpuFormat format; uint32_t stored, inside, wide; enum GpuTarget target; } formats[] = {    // stored: in memory; inside: in a tile, where it is 4 << wide bytes
    [FacetBytes] = { 4, GpuBytes, 27, 8, 0, GpuHalfTarget }, [FacetCurvedBytes] = { 4, GpuBytes, 0, 9, 1, GpuHalfTarget }, [FacetFloats] = { 16, GpuWords, 9, 10, 2, GpuFloatTarget },
    [FacetWholes] = { 16, GpuWords, 12, 2, 2, GpuWholeTarget }, [FacetDepth] = { 4, GpuDepths, 40, 0, 0, GpuNoTarget }, [FacetDepthStencil] = { 4, GpuDepths, 40, 0, 0, GpuNoTarget }, [FacetHalves] = { 8, GpuHalves, 18, 9, 1, GpuHalfTarget }
};

enum { StoreTile = 29, LoadTile = 30, DepthOfTile = 9, StencilOfTile = 10, NothingOfTile = 8 };
static void moveTile(uint32_t code, uint32_t buffer, const Texture *texture, const GpuLayout *layout, Block block, Target target, uint32_t format) {
    const GpuLevel *level = &layout->level[target.level];
    begin(code, 13);
    bits(0, 4, buffer);
    bits(4, 3, (uint32_t)level->tiling + 1);
    bits(10, 2, texture->samples > 1 ? 3 : 0);
    bits(12, 6, format);
    bits(28, 20, blockRows(layout, (int)target.level));
    bits(64, 32, block.address + placeOfTexel(layout, (int)target.level, (int)target.slice, 0, 0));
}

static int log2Of(int size) { int power = 0; while (1 << (power + 1) <= size) power++; return power; }

static void chooseTiles(void) { // as large as its tiles' memory allows: 16 KB of colors and 16 KB of depths, or 32 and 8
    static const uint8_t sizes[][2] = { { 64, 64 }, { 64, 32 }, { 32, 32 }, { 32, 16 }, { 16, 16 }, { 16, 8 }, { 8, 8 } };
    int colors = 0, depth = 4 * pass.samples;
    for (int which = 0; which < pass.colorCount; which++) { const Texture *texture = textureOf(pass.targets.colors[which].name); if (texture) colors += 4 << formats[texture->format].wide; }
    colors *= pass.samples;
    for (int index = 0; index < 7; index++) {
        int pixels = sizes[index][0] * sizes[index][1];
        pass.tileWidth = sizes[index][0];
        pass.tileHeight = sizes[index][1];
        if ((pixels * depth <= 8192 && pixels * colors <= 32768) || (pixels * depth <= 16384 && pixels * colors <= 16384)) return;
    }
}

static int growBlock(Block *block, uint32_t byteCount) {
    if (block->byteCount >= byteCount) return 1;
    giveBlock(block);
    *block = takeBlock(byteCount);
    return block->address != 0;
}

static uint32_t clearWord(const Texture *texture, const uint32_t color[4], int word) {
    Word value[4];
    for (int channel = 0; channel < 4; channel++) value[channel].u = color[channel];
    switch (texture->format) {
    case FacetBytes: return word ? 0 : byteOf(value[0].f) | byteOf(value[1].f) << 8 | byteOf(value[2].f) << 16 | byteOf(value[3].f) << 24;
    case FacetCurvedBytes: for (int channel = 0; channel < 4; channel++) value[channel].f = value[channel].f > 0 ? value[channel].f < 1 ? value[channel].f : 1 : 0;       // and the same:
    case FacetHalves: return word > 1 ? 0 : (floatToHalf(value[word * 2].f) & 0xFFFF) | floatToHalf(value[word * 2 + 1].f) << 16;
    default: return color[word];
    }
}

#define ROWS_BEHIND 64u                 // of pictureBlock: room for all of the highest tiles

static struct { const Texture *texture; Target target; int from; } joined;       // where one of the pass's colors goes too, all samples of a pixel together; texture NULL: nowhere
static const Texture *unwanted;         // whose colors and depths nobody wants after this pass, but what goes to `joined`; or NULL
static struct { uint32_t address, rowBytes, aim, aimBytes; int isWindow, height; } pictureGoes;       // height: of a canvas that goes to a window as it is, turned over; or 0       // isWindow: with alpha in the first byte, and it is all that is kept

// Runs the pass. If a picture is wanted, the first color also goes where pictureGoes says, as words 0xAARRGGBB, the lowest row first.
// The hardware may bring depths wrongly from memory for this if a side is odd.
static int canTestEarly(const Texture *depth, const Clear *clearsDepth) { return depth && (pass.early == NearerDepth || pass.early == FartherDepth) && (clearsDepth->what & 2 || !((pass.width | pass.height) & 1)); }

// The list for all tiles of the pass. without: the targets that are not stored, a bit for each; isAgain: only the others are.
static void makeDrawing(int isPictureWanted, int without, int isAgain, uint32_t *start, uint32_t *end) {
    uint32_t tiles = tileBlock.address, across = (uint32_t)((pass.width + pass.tileWidth - 1) / pass.tileWidth), down = (uint32_t)((pass.height + pass.tileHeight - 1) / pass.tileHeight);
    const Texture *depth = textureOf(pass.targets.depth.name), *otherStencil = textureOf(pass.targets.stencil.name);
    const Clear *clearsDepth = &pass.clears[FACET_COLORS];
    int hasClears = 0, hasStores = 0;
    dataEnd = (dataEnd + 63) / 64 * 64;
    listEnd = &dataEnd;
    // What is done for each tile, called from the list below.
    uint32_t tileStart = dataEnd;
    begin(125, 1);
    for (int which = 0; which < pass.colorCount; which++) {
        const Texture *texture = textureOf(pass.targets.colors[which].name);
        if (!texture) continue;
        if (pass.clears[which].what) hasClears = 1;
        else moveTile(LoadTile, (uint32_t)which, texture, &texture->layout, texture->block, pass.targets.colors[which], formats[texture->format].stored);
    }
    if (depth) {
        if (depth->format == FacetDepthStencil && !otherStencil) { if (clearsDepth->what & 4) hasClears = 1; else moveTile(LoadTile, StencilOfTile, depth, &depth->stencilLayout, depth->stencils, pass.targets.depth, 44); }
        if (clearsDepth->what & 2) hasClears = 1; else moveTile(LoadTile, DepthOfTile, depth, &depth->layout, depth->block, pass.targets.depth, 40);
    }
    if (otherStencil) moveTile(LoadTile, StencilOfTile, otherStencil, &otherStencil->stencilLayout, otherStencil->stencils, pass.targets.stencil, 44);
    begin(26, 1);
    if (pass.drawCount) {
        begin(56, 2); bits(0, 6, 2);        // the sorted lists begin with triangles
        begin(54, 5);
        begin(21, 2);                       // and here is what is in this tile
    }
    for (int which = 0; which < pass.colorCount; which++) {
        const Texture *texture = textureOf(pass.targets.colors[which].name);
        if (!texture || without >> which & 1 || (isPictureWanted && pictureGoes.isWindow && !pictureGoes.height) || (texture == unwanted && texture->samples > 1)) continue;
        moveTile(StoreTile, (uint32_t)which, texture, &texture->layout, texture->block, pass.targets.colors[which], formats[texture->format].stored);
        hasStores = 1;
    }
    if (joined.texture && !isAgain) {
        moveTile(StoreTile, (uint32_t)joined.from, joined.texture, &joined.texture->layout, joined.texture->block, joined.target, formats[joined.texture->format].stored);
        bits(10, 2, 1);
    }
    if (depth && !unwanted && !(without >> FACET_COLORS & 1)) {
        moveTile(StoreTile, DepthOfTile, depth, &depth->layout, depth->block, pass.targets.depth, 40);
        if (depth->format == FacetDepthStencil && !otherStencil) moveTile(StoreTile, StencilOfTile, depth, &depth->stencilLayout, depth->stencils, pass.targets.depth, 44);
        hasStores = 1;
    }
    if (otherStencil) { moveTile(StoreTile, StencilOfTile, otherStencil, &otherStencil->stencilLayout, otherStencil->stencils, pass.targets.stencil, 44); hasStores = 1; }
    if (isPictureWanted) {
        begin(StoreTile, 13);
        bits(10, 2, pass.samples > 1 ? 1 : 0);
        bits(12, 6, 27);
        bits(19, 1, (uint32_t)pictureGoes.isWindow);
        bits(20, 1, 1);                     // blue where red was
        bits(28, 20, pictureGoes.rowBytes);
        if (pictureGoes.height) bits(7, 1, 1);      // its first row is the last there, and the next ones go up from it
        bits(64, 32, pictureGoes.address + (pictureGoes.height ? (uint32_t)(pictureGoes.height - 1) * pictureGoes.rowBytes : 0));
        hasStores = 1;
    }
    if (!hasStores) { begin(StoreTile, 13); bits(0, 4, NothingOfTile); }
    if (hasClears) begin(25, 1);
    begin(27, 1);
    begin(18, 1);
    uint32_t tileEnd = dataEnd;

    dataEnd = (dataEnd + 63) / 64 * 64;
    uint32_t drawStart = dataEnd, base = 0;
    begin(121, 9);
    bits(4, 4, pass.colorCount ? (uint32_t)pass.colorCount - 1 : 0); bits(8, 16, (uint32_t)pass.width); bits(24, 16, (uint32_t)pass.height);
    bits(42, 1, pass.samples > 1); bits(45, 1, pass.early == FartherDepth); bits(46, 1, !canTestEarly(depth, clearsDepth)); bits(52, 3, (uint32_t)log2Of(pass.tileWidth) - 3); bits(55, 3, (uint32_t)log2Of(pass.tileHeight) - 3);
    for (int which = 0; which < (pass.colorCount ? pass.colorCount : 1); which++) {
        const Texture *texture = pass.colorCount ? textureOf(pass.targets.colors[which].name) : NULL;
        const uint32_t *color = pass.clears[which].color;
        begin(121, 9); bits(0, 3, 2); bits(3, 3, (uint32_t)which);
        if (!texture) { bits(18, 7, 0); continue; }
        uint32_t wide = formats[texture->format].wide, step = (uint32_t)pass.tileWidth * (1u << wide) / 2, words[4];
        for (int word = 0; word < 4; word++) words[word] = clearWord(texture, color, word);
        bits(7, 11, base); bits(18, 7, step - 1); bits(25, 2, wide); bits(27, 5, formats[texture->format].inside); bits(32, 32, words[0]);
        if (wide > 0) { begin(121, 9); bits(0, 3, 3); bits(3, 3, (uint32_t)which); bits(24, 32, words[1]); bits(56, 8, words[2] & 255); }
        if (wide > 1) { begin(121, 9); bits(0, 3, 4); bits(3, 3, (uint32_t)which); bits(8, 24, words[2] >> 8); bits(32, 32, words[3]); }
        base += (uint32_t)pass.tileHeight * step / 8;
    }
    begin(121, 9); bits(0, 4, 1); bits(8, 8, clearsDepth->stencil); number(16, clearsDepth->what & 2 ? clearsDepth->depth : 1);
    begin(126, 2); bits(2, 1, 1);
    begin(123, 5); bits(0, 32, tiles);
    uint32_t wide = 1, high = 1, wideCount, highCount;      // tiles are given out in groups, of which there may be 256
    for (;; ) {
        wideCount = (across + wide - 1) / wide; highCount = (down + high - 1) / high;
        if (wideCount < 256 && highCount < 256 && wideCount * highCount <= 256) break;
        if (wide < high) wide++; else high++;
    }
    begin(122, 9); bits(0, 8, wide - 1); bits(8, 8, high - 1); bits(16, 8, wideCount); bits(24, 8, highCount); bits(32, 12, across); bits(44, 12, down);
    for (int turn = 0; turn < 2; turn++) { // twice a tile that is not stored: it is cleared, and takes its new settings
        begin(124, 4);
        begin(26, 1);
        begin(StoreTile, 13); bits(0, 4, NothingOfTile);
        if (!turn) begin(25, 1);
        begin(27, 1);
    }
    begin(19, 1);
    begin(20, 9); bits(0, 32, addressOf(tileStart)); bits(32, 32, addressOf(tileEnd));
    for (uint32_t y = 0; y < highCount; y++) for (uint32_t x = 0; x < wideCount; x++) { begin(23, 3); bits(0, 8, x); bits(8, 8, y); }
    begin(13, 1);
    *start = addressOf(drawStart);
    *end = addressOf(dataEnd);
}

// Which targets nobody will look at, as it seems: a bit for each. All of the pass has to begin cleared, so that it can be done again.
static int unreadTargets(int isPictureWanted) {
    int found = 0;
    if (isPictureWanted || unwanted || pass.hasCounts || pass.targets.stencil.name || pass.inputCount > PASS_INPUTS) return 0;
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = which < FACET_COLORS ? pass.targets.colors[which] : pass.targets.depth;
        const Texture *texture = textureOf(target.name);
        if (!texture) continue;
        int all = which < FACET_COLORS ? 1 : texture->format == FacetDepthStencil ? 6 : 2;
        if ((pass.clears[which].what & all) != all) return 0;
        if (texture->idle >= PATIENCE && target.name < OWN_NAMES && texture->levels == 1 && texture->slices == 1 && !(pass.drops >> which & 1)) found |= 1 << which;
    }
    return found;
}

static int endPass(int isPictureWanted) {
    if (!pass.isOpen) return 1;
    uint32_t tiles = tileBlock.address, start, end;
    Held *held = NULL;
    int unread = unreadTargets(isPictureWanted);
    if (pass.drawCount) { listEnd = &sortEnd; begin(4, 1); }
    for (int index = 0; index < HOLDS && unread; index++) if (!holds[index].count) held = &holds[index];
    makeDrawing(isPictureWanted, pass.drops | (held ? unread : 0), 0, &start, &end);
    joined.texture = NULL;
    int isLater = !isPictureWanted || !pictureGoes.aimBytes || ownHost->showsLater;
    GpuOrder order = { .kind = isLater ? GpuRunLater : GpuRun, .tiles = tiles, .tilesBytes = tileBlock.byteCount, .states = stateBlock.address, .listStart = start, .listEnd = end, .isApart = !pass.needsEarlier };
    if (isPictureWanted) { order.aim = pictureGoes.aim; order.aimBytes = pictureGoes.aimBytes; if (isLater && order.aimBytes) { lateAim = order.aim; lateBytes = order.aimBytes; } }
    if (pass.drawCount) { order.sortStart = addressOf(sortStart); order.sortEnd = addressOf(sortEnd); }
    if (held) {
        *held = (Held){ .order = order, .number = pass.number, .turn = draftTurn, .inputCount = pass.inputCount };
        memcpy(held->inputs, pass.inputs, sizeof held->inputs);
        makeDrawing(0, ~unread, 1, &held->order.listStart, &held->order.listEnd);
        for (int which = 0; which <= FACET_COLORS; which++) if (unread >> which & 1) { held->targets[which] = which < FACET_COLORS ? pass.targets.colors[which] : pass.targets.depth; held->count++; }
    }
    int isDone = (!pass.drawCount || putMemory(addressOf(sortStart), draft + sortStart, sortEnd - sortStart, 0)) && putMemory(addressOf(dataStart), draft + dataStart, dataEnd - dataStart, 0);
    memcpy(order.settles, written, (size_t)writtenCount * sizeof written[0]);
    writtenCount = 0;
    isDone = isDone && give(&order);
    if (!isDone) hasFailed = 1;
    for (int which = 0; which < pass.colorCount; which++) {
        Texture *texture = textureOf(pass.targets.colors[which].name);
        if (texture) { texture->isJoined = 0; texture->hasLost = (texture == unwanted && texture->samples > 1) || pass.drops >> which & 1; texture->isUnread = 1; texture->isHeld = held && unread >> which & 1; }
    }
    if (pass.targets.depth.name && textureOf(pass.targets.depth.name)) {
        Texture *texture = textureOf(pass.targets.depth.name);
        texture->hasLost = unwanted != NULL || pass.drops >> FACET_COLORS & 1;
        texture->isUnread = 1;
        texture->isHeld = held && unread >> FACET_COLORS & 1;
    }
    unwanted = NULL;
    pass.isOpen = 0;
    nextDraft();
    if (!isAhead) allIsDone();
    return isDone;
}

static Clear takeClear(Target target) {
    for (int index = 0; index < clearCount; index++) if (isSame(clears[index].target, target)) { Clear found = clears[index]; clears[index] = clears[--clearCount]; return found; }
    return (Clear){ .what = 0 };
}

static void applyClear(Target target);
static int isRestoring;
static int restoreSamples(Texture *texture);

#define LISTS_ROOM (64u << 10)          // for what endPass adds
static int beginPass(const Targets *targets) {
    if (pass.isOpen && !joined.texture && memcmp(&pass.targets, targets, sizeof *targets) == 0) { pass.drops = 0; return 1; }
    if (!endPass(0)) return 0;
    if (targets->stencil.name) { // what waits to be cleared of each of the two may be more than what is drawn in here
        Texture *texture = textureOf(targets->stencil.name);
        applyClear(targets->stencil);
        applyClear(targets->depth);
        if (!beforeLook(targets->stencil.name) || !beforeChange(targets->stencil.name)) return 0;
        texture->drawnIn = pass.number + 1;
        texture->hasLost = 0;
        texture->isUnread = 1;
    }
    for (int which = 0; which < FACET_COLORS; which++) {
        Texture *texture = textureOf(targets->colors[which].name);
        int isCleared = isRestoring;
        for (int index = 0; index < clearCount; index++) isCleared |= isSame(clears[index].target, targets->colors[which]);
        if (texture && texture->hasLost && texture->joined.address && !isCleared && !restoreSamples(texture)) return 0;
    }
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = which < FACET_COLORS ? targets->colors[which] : targets->depth;
        const Texture *texture = textureOf(target.name);
        if (!texture) continue;
        int all = which < FACET_COLORS ? 1 : texture->format == FacetDepthStencil ? 6 : 2, what = 0;
        for (int index = 0; index < clearCount; index++) if (isSame(clears[index].target, target)) what = clears[index].what;
        if (((what & all) != all && !beforeLook(target.name)) || !beforeChange(target.name)) return 0;
    }
    if ((sortEnd > SORT_ROOM / 2 || dataEnd > SORT_ROOM + (DRAFT_ROOM - SORT_ROOM) / 2) && (!drawAllHeld() || !waitForAll())) return 0;     // so that it has room
    int number = pass.number + 1;
    memset(&pass, 0, sizeof pass);
    pass.number = number;
    pass.targets = *targets;
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = which < FACET_COLORS ? targets->colors[which] : targets->depth;
        Texture *texture = textureOf(target.name);
        if (!texture) continue;
        if (which < FACET_COLORS) pass.colorCount = which + 1;
        pass.width = smaller(texture->width, target.level);
        pass.height = smaller(texture->height, target.level);
        pass.samples = texture->samples;
        pass.clears[which] = takeClear(target);
        texture->drawnIn = number;
        if (texture->hasLost && !pass.clears[which].what) pass.clears[which] = (Clear){ .target = target, .what = which < FACET_COLORS ? 1 : 6, .depth = 1 };
        texture->isJoined = texture->hasLost = texture->isBlended = texture->plainRows = 0;       // from now on it is another picture
    }
    chooseTiles();
    uint32_t tiles = (uint32_t)((pass.width + pass.tileWidth - 1) / pass.tileWidth * ((pass.height + pass.tileHeight - 1) / pass.tileHeight));
    if (!growBlock(&tileBlock, tiles * 64 + (512u << 10)) || !growBlock(&stateBlock, tiles * 256)) return 0;
    pass.isOpen = 1;
    listEnd = &sortEnd;
    begin(119, 2);                              // one picture
    begin(120, 9); bits(8, 3, (uint32_t)log2Of(pass.tileWidth) - 3); bits(11, 3, (uint32_t)log2Of(pass.tileHeight) - 3); bits(32, 16, (uint32_t)pass.width - 1); bits(48, 16, (uint32_t)pass.height - 1);
    begin(19, 1);
    begin(92, 5);
    begin(6, 1);
    return 1;
}

// A clear that still waits is done now.
static void applyClear(Target target) {
    int isWaiting = 0;
    for (int index = 0; index < clearCount; index++) isWaiting |= isSame(clears[index].target, target);
    if (!isWaiting) return;
    Targets targets = { 0 };
    if (isDepth(textureOf(target.name))) targets.depth = target; else targets.colors[0] = target;
    beginPass(&targets);
    endPass(0);
}
static void applyClears(uint32_t name) { for (int index = 0; index < clearCount;) if (clears[index].target.name == name) { applyClear(clears[index].target); index = 0; } else index++; }

// MARK: - Whether something is seen

static uint32_t nextCount;              // the count that the next drawing is for, 0: none

static void leaveCounts(CountBlock *counts) { if (!counts->liveCount && counts->used == COUNTS_OF_BLOCK) { giveBlock(&counts->block); free(counts); } }
static void forgetCount(uint32_t name) {
    Named *thing = thingOf(name, CountThing);
    if (!thing) return;
    CountBlock *counts = thing->counts;
    if (pass.counting == name) pass.counting = UINT32_MAX;     // the next one with this name is another
    *thing = (Named){ .kind = NoThing };
    counts->liveCount--;
    leaveCounts(counts);
}
static int countNext(uint32_t name) {
    static CountBlock *newest;
    Named *thing = placeFor(name);
    if (!thing || (thing->kind != NoThing && thing->kind != CountThing)) return 0;
    if (thing->kind == NoThing) {
        if (!newest) {
            CountBlock *made = calloc(1, sizeof *made);
            void *none = calloc(1, GPU_PIECE);
            if (made) made->block = takeBlock(GPU_PIECE);
            int isRight = made && none && made->block.address && putMemory(made->block.address, none, GPU_PIECE, 1);
            free(none);
            if (!isRight) { if (made) giveBlock(&made->block); free(made); return 0; }
            made->lookedAt = runCount;
            newest = made;
        }
        *thing = (Named){ .kind = CountThing, .counts = newest, .place = (uint32_t)(newest->used / 16 * 1024 + newest->used % 16 * 4) };
        newest->used++;
        newest->liveCount++;
        if (newest->used == COUNTS_OF_BLOCK) newest = NULL;
    }
    nextCount = name;
    return 1;
}
static int takeCount(const FacetTakeCountCommand *command, uint8_t *to) {
    const Named *thing = thingOf(command->name, CountThing);
    uint32_t count = 0, answer = 2;
    if (!thing) return 0;
    if (command->isAwaited && ((pass.isOpen && thing->madeIn == pass.number && !endPass(0)) || !waitForAll())) return 0;
    if (!isAhead && !(pass.isOpen && thing->madeIn == pass.number)) {
        CountBlock *counts = thing->counts;
        const uint8_t *here = hereOf(counts->block.address);
        if (!here) { if (!takeMemory(counts->block.address + thing->place, &count, sizeof count)) return 0; }
        else {
            if (counts->lookedAt != runCount) { if (!lookAt(counts->block.address, GPU_PIECE)) return 0; counts->lookedAt = runCount; }
            memcpy(&count, here + thing->place, sizeof count);
        }
        answer = count != 0;
    }
    memcpy(to, &answer, sizeof answer);
    return 1;
}

static int isUsedByPass(uint32_t name) {
    if (!pass.isOpen || !name) return 0;
    if (joined.texture && joined.texture->name == name) return 1;
    for (int which = 0; which < FACET_COLORS; which++) if (pass.targets.colors[which].name == name) return 1;
    return pass.targets.depth.name == name || pass.targets.stencil.name == name;
}

// MARK: - Textures

static void forgetTexture(uint32_t name) {
    Named *thing = thingOf(name, TextureThing);
    if (!thing) return;
    if (isUsedByPass(name)) endPass(0);
    leaveHeld(name);
    for (int index = 0; index < clearCount;) if (clears[index].target.name == name) clears[index] = clears[--clearCount]; else index++;
    giveBlock(&thing->texture->block);
    giveBlock(&thing->texture->stencils);
    giveBlock(&thing->texture->joined);
    free(thing->texture);
    *thing = (Named){ .kind = NoThing };
}

static int makeTexture(const FacetTextureCommand *command) {
    forgetTexture(command->name);
    Named *thing = placeFor(command->name);
    int isDeep = command->shape == FacetDeep, samples = (int)command->samples, wide = samples > 1 ? 2 : 1;
    if (!thing || command->format < FacetBytes || command->format > FacetHalves || !command->width || !command->height || command->width > 4096 || command->height > 4096 || !command->levels || command->levels > LEVELS || (samples != 1 && samples != 4)) return 0;
    Texture *made = calloc(1, sizeof *made);
    if (!made) return 0;
    *made = (Texture){ .name = command->name, .format = command->format, .shape = (int)command->shape, .width = (int)command->width, .height = (int)command->height, .depth = isDeep ? (int)command->depth : 1, .levels = (int)command->levels, .samples = samples,
        .slices = command->shape == FacetCube ? 6 : command->shape == FacetLayers ? (int)command->depth : 1 };
    made->layout = layoutTexture(made->width * wide, made->height * wide, made->depth, made->slices, made->levels, formats[made->format].texelBytes, samples > 1);
    made->block = takeBlock(made->layout.bytes);
    int isRight = made->block.address != 0;
    if (made->format == FacetDepthStencil) {
        made->stencilLayout = layoutTexture(made->width * wide, made->height * wide, made->depth, made->slices, made->levels, 1, samples > 1);
        made->stencils = takeBlock(made->stencilLayout.bytes);
        isRight = isRight && made->stencils.address;
    }
    if (!isRight) { giveBlock(&made->block); giveBlock(&made->stencils); free(made); return 0; }
    *thing = (Named){ .kind = TextureThing, .texture = made };
    return 1;
}

// Between rows of texels, as X51 has them, and the GPU's order. A texel here is `ownBytes` large; of several samples all are together.
static void moveRows(const Texture *texture, const GpuLayout *layout, uint32_t level, uint8_t *there, uint8_t *here, int ownBytes, int first, int count, int isTaken) {
    int width = smaller(texture->width, level), bytes = layout->texelBytes, samples = texture->samples, run = samples > 1 ? 1 : bytes >= 8 ? 2 : 4;
    uint32_t start = placeOfTexel(layout, (int)level, 0, 0, 0);
    for (int row = 0; row < count; row++) for (int x = 0; x < width; x += run) for (int sample = 0; sample < samples; sample++) {
        int wide = samples > 1 ? x * 2 + (sample & 1) : x, high = samples > 1 ? (first + row) * 2 + (sample >> 1) : first + row, part = width - x < run ? width - x : run;
        uint8_t *gpu = there + (placeOfTexel(layout, (int)level, 0, wide, high) - start), *own = here + ((size_t)row * (size_t)width + (size_t)x) * (size_t)(samples * ownBytes) + sample * ownBytes;
        if (bytes == ownBytes) { if (isTaken) memcpy(own, gpu, (size_t)(part * bytes)); else memcpy(gpu, own, (size_t)(part * bytes)); continue; }
        for (int one = 0; one < part * 4; one++) { // halves
            uint16_t half;
            Word value;
            if (isTaken) { memcpy(&half, gpu + one * 2, 2); value.f = halfToFloat(half); memcpy(own + one * 4, &value, 4); }
            else { memcpy(&value, own + one * 4, 4); half = (uint16_t)floatToHalf(value.f); memcpy(gpu + one * 2, &half, 2); }
        }
    }
}

static int isPlain(const Texture *texture) { return texture->plainRows == texture->height; }

static int moveTexels(const FacetTexelsCommand *command, uint8_t *bytes, uint32_t room, int isTaken) {
    Texture *texture = textureOf(command->name);
    if (!texture || command->level >= (uint32_t)texture->levels) return 0;
    int width = smaller(texture->width, command->level), height = smaller(texture->height, command->level), count = (int)command->rowCount, first = (int)command->firstRow;
    int slices = texture->shape == FacetDeep ? smaller(texture->depth, command->level) : texture->slices, ownBytes = texture->format == FacetHalves ? 16 : formats[texture->format].texelBytes;
    size_t texels = (size_t)width * (size_t)count * (size_t)texture->samples, own = texels * (size_t)ownBytes, stencils = texture->format == FacetDepthStencil ? texels : 0;
    if (command->slice >= (uint32_t)slices || count < 1 || first < 0 || first + count > height || own + stencils > room) return 0;
    Target target = { command->name, command->slice, command->level };
    int isWhole = !isTaken && first == 0 && count == height;
    if (!isTaken && texture->format == FacetBytes && texture->levels == 1 && texture->slices == 1 && first <= texture->plainRows) { // a large picture comes in parts
        const uint32_t *pixels = (const uint32_t *)(const void *)bytes;
        size_t all = (size_t)width * (size_t)count, index = 0;
        while (index < all && pixels[index] == pixels[0]) index++;
        if (first == 0 && memcmp(texture->plain, pixels, 4) != 0) { texture->plainRows = 0; memcpy(texture->plain, pixels, 4); }
        if (index < all || memcmp(texture->plain, pixels, 4) != 0) texture->plainRows = first;
        else if (first + count > texture->plainRows) texture->plainRows = first + count;
    }
    if (isWhole) { takeClear(target); texture->hasLost = 0; } else applyClear(target);
    int isInput = isUsedByPass(command->name) || pass.inputCount > PASS_INPUTS;
    for (int input = 0; input < pass.inputCount && !isInput; input++) isInput = pass.inputs[input] == command->name;
    if (pass.isOpen && (isTaken || isInput)) endPass(0);
    if ((!isWhole && !beforeLook(command->name)) || (!isTaken && !beforeChange(command->name))) return 0;
    if (isWhole && texture->levels == 1 && texture->slices == 1) leaveHeld(command->name);
    if (texture->hasLost && !isDepth(texture) && !restoreSamples(texture)) return 0;
    texture->isJoined = texture->isJoined && isTaken;
    for (int part = 0; part < (stencils ? 2 : 1); part++) {
        const GpuLayout *layout = part ? &texture->stencilLayout : &texture->layout;
        uint32_t size = layout->level[command->level].sliceBytes, address = (part ? texture->stencils.address : texture->block.address) + placeOfTexel(layout, (int)command->level, (int)command->slice, 0, 0);
        if (!waitForAll()) return 0;
        uint8_t *here = isWhole ? hereOf(address) : lookAt(address, size), *there = here ? here : calloc(1, size);
        int isRight = there && (here || isWhole || takeMemory(address, there, size));
        if (isRight) moveRows(texture, layout, command->level, there, bytes + (part ? own : 0), part ? 1 : ownBytes, first, count, isTaken);
        if (isRight && !isTaken) isRight = putMemory(address, there, size, 0);
        if (!here) free(there);
        if (!isRight) return 0;
    }
    return 1;
}

// With the pass that is open, and draws in it, the joined picture of that canvas is made too.
static int joinCanvas(Texture *canvas) {
    static Texture whole;
    if (!canvas->joined.address) {
        canvas->joinedLayout = layoutTexture(canvas->width, canvas->height, 1, 1, 1, formats[canvas->format].texelBytes, 0);
        canvas->joined = takeBlock(canvas->joinedLayout.bytes);
        if (!canvas->joined.address) return 0;
    }
    whole = (Texture){ .name = OWN_NAMES + JoinedTexture, .format = canvas->format, .width = canvas->width, .height = canvas->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1, .layout = canvas->joinedLayout, .block = canvas->joined };
    ownTextures[JoinedTexture] = &whole;
    joined.texture = &whole; joined.target = (Target){ whole.name, 0, 0 }; joined.from = 0;
    return 1;
}

static int takePicture(const FacetPictureCommand *command, uint8_t *bytes, uint32_t room) {
    Texture *texture = textureOf(command->name);
    uint32_t row = command->width * 4;
    // In another size it is made of what is fetched.
    if (!texture || texture->shape != FacetFlat || texture->format != FacetBytes || (int)command->width != texture->width || (int)command->height != texture->height || command->rowCount > command->height || command->firstRow > command->height - command->rowCount || row * command->rowCount > room) return 0;
    if (!command->firstRow) { // the others come from the same
        Target target = { command->name, 0, 0 };
        uint32_t bytesWanted = row * (command->height + ROWS_BEHIND);
        if (pictureBlock.byteCount < bytesWanted) { endPass(0); if (!growBlock(&pictureBlock, bytesWanted)) return 0; }
        if (!pass.isOpen || joined.texture || !isSame(pass.targets.colors[0], target)) { Targets targets = { .colors = { target } }; if (!beginPass(&targets)) return 0; }
        if (texture->samples > 1 && !joinCanvas(texture)) return 0;
        if (command->isLast) unwanted = texture;
        pictureGoes.address = pictureBlock.address; pictureGoes.rowBytes = row; pictureGoes.aim = pictureGoes.aimBytes = 0; pictureGoes.isWindow = pictureGoes.height = 0;
        if (!endPass(1)) return 0;
        texture->isJoined = texture->samples > 1;
    }
    uint32_t lowest = pictureBlock.address + (command->height - command->firstRow - command->rowCount) * row, *pixels = (uint32_t *)(void *)bytes;
    const uint8_t *here = lookAt(lowest, command->rowCount * row);
    if (!here && !takeMemory(lowest, bytes, command->rowCount * row)) return 0;
    // A page has the highest row first.
    if (here) for (uint32_t line = 0; line < command->rowCount; line++) memcpy(bytes + line * row, here + (command->rowCount - 1 - line) * row, row);
    else for (uint32_t low = 0, high = command->rowCount; low + 1 < high; low++) {
        uint32_t *one = pixels + low * command->width, *other = pixels + --high * command->width;
        for (uint32_t x = 0; x < command->width; x++) { uint32_t pixel = one[x]; one[x] = other[x]; other[x] = pixel; }
    }
    if (!command->hasAlpha) for (uint32_t index = 0; index < command->width * command->rowCount; index++) pixels[index] |= 0xFF000000;
    else for (uint32_t index = 0; index < command->width * command->rowCount; index++) {
        uint32_t pixel = pixels[index], alpha = pixel >> 24, red = pixel >> 16 & 255, green = pixel >> 8 & 255, blue = pixel & 255;
        if (alpha == 255) continue;
        if (!command->isWeakened) { red = (red * alpha + 127) / 255; green = (green * alpha + 127) / 255; blue = (blue * alpha + 127) / 255; }
        if (red > alpha) red = alpha;           // it would be brighter than it can be
        if (green > alpha) green = alpha;
        if (blue > alpha) blue = alpha;
        pixels[index] = alpha << 24 | red << 16 | green << 8 | blue;
    }
    return 1;
}

// MARK: - Buffers

#define BEHIND 64                       // it may read a little further than it needs
static int putBuffer(const FacetBufferCommand *command, const uint8_t *bytes) {
    Named *thing = placeFor(command->name);
    if (!thing || !command->size || command->offset > command->size || command->byteCount > command->size - command->offset) return 0;
    if (thing->kind != BufferThing) *thing = (Named){ .kind = BufferThing };
    int isAll = !command->offset && command->byteCount == command->size, isFresh = 0;
    if (!isAll && !beforeChange(command->name)) return 0;
    if (!command->offset && (pass.isOpen || (isAll && (isAhead || heldCount())) || thing->buffer.byteCount != command->size + BEHIND)) {     // something may still be drawn with what was there
        if (!isAll && !beforeChange(command->name)) return 0;
        giveBlock(&thing->buffer);
        thing->buffer = takeBlock(command->size + BEHIND);
        isFresh = 1;
    }
    return thing->buffer.address && putMemory(thing->buffer.address + command->offset, bytes, command->byteCount, isFresh);
}

// MARK: - Programs

static void forgetVariants(Program *program) {
    while (program->variants) {
        Variant *variant = program->variants;
        program->variants = variant->next;
        for (int which = 0; which < 3; which++) freeGpuCode(&variant->codes[which]);
        giveBlock(&variant->block);
        free(variant);
    }
}
static void freeProgram(Program *program) {
    forgetVariants(program);
    freeGpuCode(&program->kernel);
    giveBlock(&program->kernelBlock);
    for (int side = 0; side < 2; side++) for (int which = 0; which < 5; which++) free(program->memory[side][which]);
    free(program->flat);
    free(program);
}

static void *copyOf(const void *bytes, size_t byteCount) { void *made = malloc(byteCount + 4); if (made && byteCount) memcpy(made, bytes, byteCount); return made; }

static int isInWork(int32_t place, size_t byteCount, uint32_t room) { return place >= 0 && byteCount <= room && (uint32_t)place <= room - byteCount; }

#define MOST_LINKS 64                   // numbers from a corner to a pixel, by the hardware
static int readShaderOf(Program *program, int side, const FacetShader *from, const uint8_t *work, uint32_t room) {
    Shader *shader = &program->shaders[side];
    size_t looks = (size_t)from->lookCount * sizeof(FacetLook), tables = (size_t)(from->spreadCount * 2 + from->linkCount) * 4 + looks;
    if (from->lookCount > 64 || from->linkCount > MOST_LINKS || !isInWork(from->steps, (size_t)from->stepCount * sizeof(Step), room) || !isInWork(from->tables, tables, room) || !isInWork(from->constants, (size_t)from->constantCount * 4, room)) return 0;
    const int32_t *table = (const int32_t *)(const void *)(work + from->tables);
    void **memory = program->memory[side];
    uint16_t *spread = memory[0] = malloc((size_t)from->spreadCount * sizeof shader->spread[0] + 4);
    TextureUse *uses = memory[1] = calloc((size_t)from->lookCount + 1, sizeof *uses);
    memory[2] = copyOf(work + from->steps, (size_t)from->stepCount * sizeof(Step));
    memory[3] = copyOf(work + from->constants, (size_t)from->constantCount * 4);
    memory[4] = copyOf(table + from->spreadCount * 2, (size_t)from->linkCount * 4);
    if (!spread || !uses || !memory[2] || !memory[3] || !memory[4]) return 0;
    for (int index = 0; index < from->spreadCount * 2; index++) spread[index] = (uint16_t)table[index];
    for (int index = 0; index < from->lookCount; index++) {
        FacetLook look;
        memcpy(&look, (const uint8_t *)(table + from->spreadCount * 2 + from->linkCount) + (size_t)index * sizeof look, sizeof look);
        uses[index] = (TextureUse){ .number = index, .shape = (enum SamplerShape)look.shape, .kind = (enum LookKind)look.kind, .isShadow = look.isShadow, .hasBias = look.hasBias, .isWhole = look.isWhole, .level = look.level };
        if (isImageLook(uses[index].kind)) { uses[index].format = look.hasBias; uses[index].hasBias = 0; }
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

#define CAPTURING (4u << FACET_COLORS * 2)       // of a Variant's kind: its corners go into buffers, and nothing is drawn
#define FADES (2u << FACET_COLORS * 2)  // likewise: alpha says how many samples are drawn
#define POINTS (1u << FACET_COLORS * 2) // likewise: it draws points; the bits below: two for each color's enum GpuTarget
static const FacetCaptureCommand *capturing;    // what is drawn now is only for this; or NULL
#define MADE_WHOLE 32                   // likewise: from this bit on, for each attribute whether its floats are to be whole numbers
static Variant *variantFor(Program *program, uint64_t kind) {
    for (Variant *variant = program->variants; variant; variant = variant->next) if (variant->kind == kind) return variant->problem ? NULL : variant;
    Variant *made = calloc(1, sizeof *made);
    if (!made) return NULL;
    enum GpuTarget targets[FACET_COLORS];
    int inputs[FACET_ATTRIBUTES * 4], inputCount = 0;
    uint8_t becomesWhole[FACET_ATTRIBUTES * 4];
    for (int which = 0; which < FACET_COLORS; which++) targets[which] = (enum GpuTarget)(kind >> which * 2 & 3);
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) if (program->isUsed[attribute]) for (int one = 0; one < 4; one++) { becomesWhole[inputCount] = kind >> (MADE_WHOLE + attribute) & 1; inputs[inputCount++] = program->inputs[attribute][one]; }
    made->kind = kind;
    static const Shader none = { .isFragment = 1, .isModern = 1, .pointSize = -1, .depth = -1, .discarded = -1, .fragPlace = { -1, -1, -1, -1 }, .isFront = -1, .pointPlace = { -1, -1 }, .number = -1, .instance = -1 };
    int captures = (kind & CAPTURING) != 0;
    made->codes[0] = translatePixels(captures ? &none : &program->shaders[1], program->links[1], program->flat, captures ? 0 : program->linkCount, targets, FACET_COLORS, (kind & FADES) != 0);
    for (int isSorting = 0; isSorting < 2; isSorting++) made->codes[1 + isSorting] = translateCorners(&program->shaders[0], inputs, becomesWhole, inputCount, program->links[0], isSorting || captures ? 0 : program->linkCount, (kind & POINTS) != 0, isSorting, program->captured, isSorting && captures ? program->capturedCount : 0);
    uint32_t place = 0, places[3];
    for (int which = 0; which < 3; which++) {
        if (made->codes[which].problem) made->problem = made->codes[which].problem;
        places[which] = place;
        place += ((uint32_t)made->codes[which].wordCount * 8 + 63) / 64 * 64 + 256;       // it reads ahead
    }
    for (int which = 0; which < 3; which++) if (made->codes[which].usesAside && !asideBlock.address && !made->problem) {
        asideBlock = takeBlock(GPU_ASIDE_BYTES);
        if (!asideBlock.address) made->problem = "there is no memory for what it puts aside";
    }
    if (!made->problem) {
        made->block = takeBlock(place);
        if (!made->block.address) made->problem = "there is no memory for it";
    }
    for (int which = 0; which < 3 && !made->problem; which++) {
        made->addresses[which] = made->block.address + places[which];
        if (!putMemory(made->addresses[which], made->codes[which].words, (uint32_t)made->codes[which].wordCount * 8, 0)) made->problem = "it cannot be sent";
    }
    made->next = program->variants;
    program->variants = made;
    return made->problem ? NULL : made;
}

static int makeProgram(const FacetProgramCommand *command, const uint8_t *work, uint32_t room) {
    Named *thing = placeFor(command->name);
    Program *made = calloc(1, sizeof *made);
    if (!thing || !made) { free(made); return 0; }
    made->flat = calloc(MOST_LINKS, 1);
    int isRight = made->flat && readShaderOf(made, 0, &command->shaders[0], work, room) && readShaderOf(made, 1, &command->shaders[1], work, room);
    if (isRight) {
        // Shader.c knows a pixel's colors by their number; here they are always as many.
        made->shaders[1].outputRegisters = copyOf(command->shaders[1].outputs, sizeof command->shaders[1].outputs);
        for (int link = 0; link < made->linkCount; link++) made->flat[link] = command->flat[link / 32] >> link % 32 & 1;
        for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) for (int one = 0; one < 4; one++) { made->inputs[attribute][one] = command->inputs[attribute][one]; if (command->inputs[attribute][one] >= 0) made->isUsed[attribute] = 1; }
        isRight = made->shaders[1].outputRegisters && variantFor(made, GpuHalfTarget) != NULL;
    }
    if (!isRight) { free(made->shaders[1].outputRegisters); freeProgram(made); return 0; }
    *thing = (Named){ .kind = ProgramThing, .program = made };
    return 1;
}

// MARK: - Drawing

enum { Always = 7 };
static uint32_t testOf(uint32_t function) { return function >= GL_NEVER && function <= GL_ALWAYS ? function - GL_NEVER : Always; }
static uint32_t factorOf(uint32_t factor) {
    switch (factor) {
    case 0: return 0;
    case 0x300: return 2; case 0x301: return 3; case 0x302: return 6; case 0x303: return 7; case 0x304: return 8; case 0x305: return 9; case 0x306: return 4; case 0x307: return 5; case 0x308: return 14;
    case 0x8001: return 10; case 0x8002: return 11; case 0x8003: return 12; case 0x8004: return 13;
    default: return 1;
    }
}
static uint32_t equationOf(uint32_t equation) { return equation == 0x800A ? 1 : equation == 0x800B ? 2 : equation == 0x8007 ? 3 : equation == 0x8008 ? 4 : 0; }
static uint32_t changeOf(uint32_t change) { // of a stencil
    switch (change) { case 0: return 0; case 0x1E01: return 2; case 0x1E02: return 3; case 0x1E03: return 4; case 0x150A: return 5; case 0x8507: return 6; case 0x8508: return 7; default: return 1; }
}
static int isPacked(uint32_t type) { return type == GL_INT_2101010 || type == GL_UNSIGNED_INT_2101010; }
static uint32_t attributeBytes(const FacetAttribute *own);
static int typeBytes(uint32_t type) { return type == GL_BYTE || type == GL_UNSIGNED_BYTE ? 1 : type == GL_SHORT || type == GL_UNSIGNED_SHORT || type == GL_HALF_FLOAT ? 2 : 4; }

static Target targetOf(FacetTarget target) { return (Target){ target.name, target.slice, target.level }; }
static int isTarget(Target target, const Texture *texture) { return texture && target.level < (uint32_t)texture->levels && target.slice < (uint32_t)(texture->shape == FacetDeep ? smaller(texture->depth, target.level) : texture->slices); }

static uint32_t attributeBytes(const FacetAttribute *own) { return (uint32_t)typeBytes(own->type) * (isPacked(own->type) ? 1 : own->size); }

static int canLook(const FacetTexture *looked, const TextureUse *use) {
    const Texture *texture = textureOf(looked->name);
    int isSmooth = looked->magnified != GL_NEAREST || (looked->minimum != GL_NEAREST && looked->minimum != GL_NEAREST_MIPMAP_NEAREST);
    return !looked->name || (texture && texture->samples == 1 && texture->shape == (int)use->shape && looked->last < (uint32_t)texture->levels && !(texture->format == FacetFloats && isSmooth && use->kind != LookTexel));
}

typedef struct { Targets targets; Variant *variant; int width, height; } Plan;
// Whether it can be drawn. If not, X51 does it by itself.
static int makePlan(const FacetDrawCommand *command, Program *program, Plan *plan) {
    int samples = 0, isWide = 0;
    uint64_t kind = command->mode == GL_POINTS ? POINTS : 0;
    memset(plan, 0, sizeof *plan);
    for (int which = 0; which <= FACET_COLORS; which++) {
        Target target = targetOf(which < FACET_COLORS ? command->colors[which] : command->depth.name ? command->depth : command->stencil);
        const Texture *texture = textureOf(target.name);
        if (!target.name) continue;
        if (!isTarget(target, texture) || isDepth(texture) != (which == FACET_COLORS)) return 0;
        int width = smaller(texture->width, target.level), height = smaller(texture->height, target.level);
        if (samples && (samples != texture->samples || plan->width != width || plan->height != height)) return 0;
        samples = texture->samples; plan->width = width; plan->height = height;
        if (which < FACET_COLORS) { plan->targets.colors[which] = target; kind |= (uint32_t)formats[texture->format].target << which * 2; isWide |= formats[texture->format].wide == 2; }
        else plan->targets.depth = target;
    }
    if (command->depth.name && command->stencil.name) {
        Target target = targetOf(command->stencil);
        const Texture *texture = textureOf(target.name);
        if (!isTarget(target, texture) || texture->format != FacetDepthStencil || texture->samples != samples || smaller(texture->width, target.level) != plan->width || smaller(texture->height, target.level) != plan->height) return 0;
        if (!isSame(target, plan->targets.depth)) plan->targets.stencil = target;
        if (plan->targets.stencil.name && plan->targets.stencil.name == plan->targets.depth.name) return 0;       // two parts of one: it is not kept that way
    }
    if (!samples || (command->blends && isWide)) return 0;
    if (command->fadesByAlpha && samples > 1) kind |= FADES;
    if (!command->colorMask) kind &= POINTS | FADES;        // only depths: its colors need not be known
    if (capturing) kind = CAPTURING;
    const Shader *pixel = &program->shaders[1];
    if ((pixel->pointPlace[0] >= 0 || pixel->pointPlace[1] >= 0) && command->mode != GL_POINTS) return 0;
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side].textureCount; index++) {
        const TextureUse *use = &program->shaders[side].textures[index];
        const FacetTexture *looked = &command->textures[side][program->units[side][index]];
        if (!looked->name) continue;
        if (!canLook(looked, use)) return 0;
        for (int which = 0; which <= FACET_COLORS; which++) if ((which < FACET_COLORS ? plan->targets.colors[which] : plan->targets.depth).name == looked->name) return 0;
        if (plan->targets.stencil.name == looked->name) return 0;
    }
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) {
        const FacetAttribute *own = &command->attributes[attribute];
        if (!program->isUsed[attribute] || !own->buffer) continue;
        const Named *buffer = thingOf(own->buffer, BufferThing);
        if (!buffer || !buffer->buffer.address || own->offset + attributeBytes(own) > buffer->buffer.byteCount - BEHIND || own->divisor > 0xFFFF) return 0;
        if (own->isWhole == 2) kind |= (uint64_t)1 << (MADE_WHOLE + attribute);
    }
    if (command->elements) { const Named *buffer = thingOf(command->elements, BufferThing); if (!buffer || !buffer->buffer.address) return 0; }
    plan->variant = variantFor(program, kind);
    return plan->variant != NULL;
}

// What is looked at where there is no texture: black, not to be seen through; or a depth of 0.
static uint32_t emptyTexture(int isShadow, int isWhole) {
    static Block block;
    if (!block.address) {
        uint32_t *words = calloc(1, GPU_PAGE * 2);
        block = takeBlock(GPU_PAGE * 2);
        if (!words || !block.address) { free(words); return 0; }
        for (int slice = 0; slice < 6; slice++) for (int texel = 0; texel < 16; texel++) words[slice * 16 + texel] = 0xFF000000;
        for (int slice = 0; slice < 6; slice++) for (int texel = 0; texel < 4; texel++) words[GPU_PAGE / 4 + slice * 16 + texel * 4 + 3] = 1;
        putMemory(block.address, words, GPU_PAGE * 2, 0);
        free(words);
    }
    return block.address + (isShadow ? 1024 : isWhole ? GPU_PAGE : 0);
}

static void describeLook(const FacetTexture *looked, const TextureUse *use, uint32_t *state, uint32_t *sampler) {
    const Texture *texture = textureOf(looked->name);
    uint32_t words[6];
    if (texture) describeTexture(&texture->layout, texture->block.address, formats[texture->format].format, texture->format == FacetCurvedBytes, (int)looked->base, (int)looked->last, words);
    else {
        GpuLayout layout = layoutTexture(1, 1, 1, use->shape == SamplerCube ? 6 : 1, 1, use->isWhole ? 16 : 4, 0);
        layout.level[0].offset = 0;
        describeTexture(&layout, emptyTexture(use->isShadow, use->isWhole), use->isShadow ? GpuDepths : use->isWhole ? GpuWords : GpuBytes, 0, 0, 0, words);
    }
    *state = putData(words, sizeof words, 32);
    Looking looking = { .minimum = (int)looked->minimum, .magnified = (int)looked->magnified, .wrap = { (int)looked->wrap[0], (int)looked->wrap[1], (int)looked->wrap[2] }, .compares = (int)looked->compares, .compareFunction = (int)looked->compareFunction, .leastLevel = looked->leastLevel, .mostLevel = looked->mostLevel };
    if (!texture || (isDepth(texture) && !use->isShadow)) looking.minimum = looking.magnified = GL_NEAREST;
    describeSampler(&looking, use->shape, words);
    *sampler = putData(words, sizeof words, 32);
}

static float *viewScale(const FacetDrawCommand *command) { // half of its width and height, how depths go, and its middle
    static float scale[6];
    scale[0] = (float)command->viewport[2] / 2; scale[1] = (float)command->viewport[3] / 2;
    scale[2] = (command->depthRange[1] - command->depthRange[0]) / 2; scale[3] = (command->depthRange[1] + command->depthRange[0]) / 2;
    if (command->fromZero) { scale[2] = command->depthRange[1] - command->depthRange[0]; scale[3] = command->depthRange[0]; }
    scale[4] = (float)command->viewport[0] + scale[0]; scale[5] = (float)command->viewport[1] + scale[1];
    return scale;
}

// What only one that calculates wants: the images' looks are among the others.
typedef struct { const FacetComputeCommand *command; const int (*imageSizes)[3]; uint32_t nothing, storages[FACET_STORAGES + 1], words[FACET_STORAGES + 1]; } Calculation;

static uint32_t putNumbers(const GpuCode *code, const Program *program, int side, const FacetTexture *textures, const float *scale, const uint32_t *uniforms, const uint32_t *same, const uint32_t (*looks)[2], const Calculation *calculation) {
    uint32_t place = takeData((uint32_t)(code->numberCount + 1) * 4, 16), *to = (uint32_t *)(void *)(draft + place);
    uint32_t uniformPlace = code->readsUniforms ? putData(uniforms, (uint32_t)program->shaders[side].uniformWords * 4, 64) : 0;
    for (int index = 0; index < code->numberCount; index++) {
        uint32_t value = code->numbers[index].value, bits = 0;
        switch (code->numbers[index].kind) {
        case GpuConstant: bits = value; break;
        case GpuSame: bits = same[value]; break;
        case GpuUniform: bits = uniforms[value]; break;
        case GpuSameInverse: { Word one; one.u = same[value]; bits = bitsOf(1 / one.f); break; }
        case GpuScaleX: bits = bitsOf(scale[0] * 64); break;
        case GpuScaleY: bits = bitsOf(scale[1] * 64); break;
        case GpuScaleZ: bits = bitsOf(scale[2]); break;
        case GpuOffsetZ: bits = bitsOf(scale[3]); break;
        case GpuTexture: bits = looks[value >> 4][0] | (value & 15); break;
        case GpuSampler: bits = looks[value >> 4][1] | (value & 15); break;
        case GpuUniformPlace: bits = uniformPlace + value * 4; break;
        case GpuAside: bits = asideBlock.address; break;
        case GpuStorage: bits = calculation->storages[value]; break;
        case GpuStorageWords: bits = calculation->words[value]; break;
        case GpuNothing: bits = calculation->nothing; break;
        case GpuGroups: bits = calculation->command->counts[value]; break;
        case GpuImage: bits = looks[value >> 4][0] | (value & 15); break;
        case GpuImageSize: bits = (uint32_t)calculation->imageSizes[value >> 4][value & 15]; break;
        case GpuTextureSize: {
            const FacetTexture *looked = &textures[program->units[side][value >> 4]];
            const Texture *texture = textureOf(looked->name);
            if (texture) bits = (uint32_t)((value & 7) == 0 ? smaller(texture->width, looked->base) : (value & 7) == 1 ? smaller(texture->height, looked->base) : texture->shape == FacetDeep ? smaller(texture->depth, looked->base) : texture->slices);
            if (value & 8) bits = bitsOf((float)bits);
            break;
        }
        }
        to[index] = bits;
    }
    return addressOf(place);
}

static uint32_t least(uint32_t one, uint32_t other) { return one < other ? one : other; }
static uint32_t most(uint32_t one, uint32_t other) { return one > other ? one : other; }

// What a corner is given: where it lies, how it is made of bytes, and how far the next is.
static int putAttributes(const FacetDrawCommand *command, const Program *program, uint32_t (*records)[4], int *isInstanced) {
    int count = 0;
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) {
        const FacetAttribute *own = &command->attributes[attribute];
        if (!program->isUsed[attribute]) continue;
        uint32_t *record = records[count++];
        if (!own->buffer) { // the same everywhere, as bits
            record[0] = putData(own->fixed, 16, 16); record[1] = 6u << 2 | 1u << 7 | 0x4400; record[2] = 0; record[3] = 0xFFFFFF;
            continue;
        }
        const Block *buffer = &thingOf(own->buffer, BufferThing)->buffer;
        uint32_t type = own->type == GL_FLOAT ? 2 : own->type == GL_HALF_FLOAT ? 1 : isPacked(own->type) ? 7 : typeBytes(own->type) == 1 ? 4 : typeBytes(own->type) == 2 ? 5 : 6, size = attributeBytes(own);
        int isSigned = own->type == GL_BYTE || own->type == GL_SHORT || own->type == GL_INT || own->type == GL_INT_2101010;
        record[0] = buffer->address + own->offset;
        record[1] = (isPacked(own->type) ? 0 : own->size & 3) | type << 2 | (uint32_t)isSigned << 5 | (uint32_t)(own->isNormal != 0) << 6 | (uint32_t)(own->isWhole == 1 && type > 2) << 7 | 0x4400 | own->divisor << 16;
        record[2] = own->stride;
        record[3] = own->stride ? (buffer->byteCount - BEHIND - own->offset - size) / own->stride : 0xFFFFFF;
        *isInstanced |= own->divisor != 0;
    }
    if (count) return count;
    // It wants to have one at least.
    static const uint32_t nothing[4];
    records[0][0] = putData(nothing, 16, 16); records[0][1] = 1 | 2u << 2 | 0x1100; records[0][2] = 0; records[0][3] = 0xFFFFFF;
    return 1;
}

static void putStencil(const FacetStencil *own, int isBack) {
    begin(80, 6);
    bits(0, 8, own->reference); bits(8, 8, own->reads); bits(16, 3, testOf(own->function)); bits(19, 3, changeOf(own->fails)); bits(22, 3, changeOf(own->depthFails)); bits(25, 3, changeOf(own->passes));
    bits(28 + (uint32_t)isBack, 1, 1); bits(32, 8, own->writes);
}

// Hidden pixels are left out before their program runs, by depths that are kept for that in a tile. These have to go one way only
// in a pass. 1: not for this drawing, as its hidden pixels do something, or its depths are not known before.
static int isTestedLate(const FacetDrawCommand *command, int hasOwnDepth) {
    int isTested = command->depth.name && command->depthFunction, writes = isTested && command->writesDepth, isLate;
    uint32_t test = isTested ? testOf(command->depthFunction) : Always;
    int way = test == 1 || test == 3 ? NearerDepth : test == 4 || test == 6 ? FartherDepth : AnyDepth;
    isLate = hasOwnDepth || test == 5 || test == Always;
    if (command->hasStencil) for (int side = 0; side < 2; side++) {
        const FacetStencil *own = &command->stencils[side];
        int mayFail = testOf(own->function) != Always;
        if (mayFail && writes) pass.early = LateDepth;                  // then it does not write what it seems to
        if (own->writes && (changeOf(own->depthFails) != 1 || (mayFail && changeOf(own->fails) != 1))) isLate = 1;
    }
    if (writes && (hasOwnDepth || test == 5 || test == Always)) pass.early = LateDepth;
    if (way == AnyDepth || pass.early == LateDepth) return isLate;
    if (pass.early == AnyDepth) { if (!isLate) pass.early = way; else if (writes) pass.early = LateDepth; }
    else if (pass.early != way) { isLate = 1; if (writes) pass.early = LateDepth; }
    return isLate;
}

static void putMiddle(float middle, uint32_t *fine, uint32_t *coarse) { // coarse: in 64 pixels, for what is below 0
    int blocks = middle < 0 ? (int)(-middle / 64) + 1 : 0;
    *fine = (uint32_t)((middle + 64 * (float)blocks) * 256 + 0.5f);
    *coarse = (uint32_t)-blocks & 1023;
}

#define CAPTURED_MOST FACET_CAPTURED_WORDS
static void putCaptures(void) { // which words go to which buffer, at most 16 in one step
    int count = 0, first = GPU_PLACE_WORDS;
    uint16_t steps[FACET_CAPTURES + CAPTURED_MOST / 16];
    for (int part = 0; part < FACET_CAPTURES; part++) for (int left = (int)capturing->partWords[part]; left > 0; left -= 16) {
        int some = left < 16 ? left : 16;
        steps[count++] = (uint16_t)(first | (some - 1) << 8 | part << 12);
        first += some;
    }
    begin(74, 2); bits(0, 5, (uint32_t)count); bits(7, 1, 1);
    memcpy(draft + *listEnd, steps, (size_t)count * 2);
    *listEnd += (uint32_t)count * 2;
    for (uint32_t part = 0; part < FACET_CAPTURES; part++) if (capturing->partWords[part]) {
        const FacetStorage *to = &capturing->parts[part];
        begin(73, 9); bits(0, 2, part); bits(2, 30, to->byteCount / 4); bits(32, 32, thingOf(to->buffer, BufferThing)->buffer.address + to->offset);
    }
}

static int draw(const FacetDrawCommand *command, Program *program, const uint32_t *const uniforms[2], const uint32_t *const same[2]) {
    Plan plan;
    uint32_t counted = nextCount;
    nextCount = 0;                  // what has to be drawn before this is for nobody
    if (!makePlan(command, program, &plan)) return 0;
    const float *scale = viewScale(command);
    // Nothing is drawn outside of the picture, the viewport, and what WebGL says.
    int left = command->area[0] > command->viewport[0] ? command->area[0] : command->viewport[0], low = command->area[1] > command->viewport[1] ? command->area[1] : command->viewport[1];
    int right = command->area[2] < command->viewport[0] + command->viewport[2] ? command->area[2] : command->viewport[0] + command->viewport[2], high = command->area[3] < command->viewport[1] + command->viewport[3] ? command->area[3] : command->viewport[1] + command->viewport[3];
    if (left < 0) left = 0;
    if (low < 0) low = 0;
    if (right > plan.width) right = plan.width;
    if (high > plan.height) high = plan.height;
    int isTriangles = command->mode >= GL_TRIANGLES, linkCount = program->linkCount;
    if (left >= right || low >= high || !command->count || !command->copies || (isTriangles && command->culls == 0x408)) return 1;
    // What was captured before in this pass may not be there yet for the next of its corners.
    uint32_t read[FACET_ATTRIBUTES + 1];
    int readCount = 0;
    for (int attribute = 0; attribute < FACET_ATTRIBUTES; attribute++) if (program->isUsed[attribute] && command->attributes[attribute].buffer) read[readCount++] = command->attributes[attribute].buffer;
    if (command->elements) read[readCount++] = command->elements;
    int lastMade = 0;
    for (int index = 0; index < readCount; index++) { int madeIn = thingOf(read[index], BufferThing)->madeIn; if (madeIn > lastMade) lastMade = madeIn; }
    if (pass.isOpen && lastMade == pass.number && !endPass(0)) return 0;
    // What it looks at has to be finished.
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side].textureCount; index++) {
        uint32_t name = command->textures[side][program->units[side][index]].name;
        applyClears(name);
        if (isUsedByPass(name) && !endPass(0)) return 0;
        if (!beforeLook(name)) return 0;
    }
    // Depths nobody tests need not be brought from memory, unless they are there already.
    if (plan.targets.depth.name && !command->depthFunction && !command->hasStencil && !(pass.isOpen && isSame(pass.targets.depth, plan.targets.depth))) {
        int isCleared = 0;
        for (int index = 0; index < clearCount; index++) isCleared |= isSame(clears[index].target, plan.targets.depth);
        if (!isCleared) plan.targets.depth = (Target){ 0, 0, 0 };
    }
    const GpuCode *codes = plan.variant->codes;
    uint32_t room = LISTS_ROOM + 8192;
    for (int which = 0; which < 3; which++) room += (uint32_t)codes[which].numberCount * 4 + 64 + (codes[which].readsUniforms ? (uint32_t)program->shaders[which == 0].uniformWords * 4 + 64 : 0);
    for (int side = 0; side < 2; side++) room += (uint32_t)program->shaders[side].textureCount * 64;
    if (pass.isOpen && (dataEnd + room > DRAFT_ROOM || sortEnd + 1024 > SORT_ROOM) && !endPass(0)) return 0;
    if (!pass.isOpen && dataEnd + room > DRAFT_ROOM && (!drawAllHeld() || !waitForAll())) return 0;
    if (room > DRAFT_ROOM - SORT_ROOM || !beginPass(&plan.targets)) return 0;
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side].textureCount; index++) { Texture *texture = textureOf(command->textures[side][program->units[side][index]].name); if (texture) { texture->lookedIn = pass.number; noteInput(texture->name); if (!side && texture->drawnIn && texture->drawnIn > pass.number - 3) pass.needsEarlier = 1; } }
    for (int index = 0; index < readCount; index++) noteInput(read[index]);
    if (lastMade && lastMade > pass.number - 3) pass.needsEarlier = 1;

    uint32_t looks[2][64][2], record[8 + FACET_ATTRIBUTES * 4], attributes[FACET_ATTRIBUTES][4], sizes[2];
    int isInstanced = command->copies > 1;
    for (int side = 0; side < 2; side++) for (int index = 0; index < program->shaders[side].textureCount; index++) describeLook(&command->textures[side][program->units[side][index]], &program->shaders[side].textures[index], &looks[side][index][0], &looks[side][index][1]);
    int attributeCount = putAttributes(command, program, attributes, &isInstanced);
    for (int which = 0; which < 2; which++) sizes[which] = most(((uint32_t)attributeCount * 4 + (uint32_t)codes[1 + which].readsNumber + (uint32_t)codes[1 + which].readsInstance + 7) / 8, ((uint32_t)codes[1 + which].outputWords + 7) / 8);
    record[0] = (uint32_t)(command->mode == GL_POINTS && !capturing) | 1u << 1 | (uint32_t)codes[2].readsNumber << 2 | (uint32_t)codes[2].readsInstance << 3 | (uint32_t)codes[1].readsNumber << 5 | (uint32_t)codes[1].readsInstance << 6
        | (uint32_t)codes[0].writesDepth << 8 | (uint32_t)isTestedLate(command, program->shaders[1].depth >= 0) << 9 | 1u << 12 | (codes[0].readsPoint ? 0 : 1u << 18) | (uint32_t)linkCount << 24;
    record[1] = sizes[1] | sizes[0] << 16;
    for (int which = 0; which < 3; which++) {
        int side = which == 0;
        record[2 + which * 2] = plan.variant->addresses[which] | (uint32_t)codes[which].isFourWay | (codes[which].isInParts ? 0 : 2);
        record[3 + which * 2] = putNumbers(&codes[which], program, side, command->textures[side], scale, uniforms[side], same[side], (const uint32_t (*)[2])looks[side], NULL);
    }
    memcpy(record + 8, attributes, (size_t)attributeCount * 16);
    uint32_t recordAddress = putData(record, 32 + (uint32_t)attributeCount * 16, 32), fine, coarse;

    listEnd = &sortEnd;
    begin(107, 9); bits(0, 16, (uint32_t)left); bits(16, 16, (uint32_t)low); bits(32, 16, (uint32_t)(right - left)); bits(48, 16, (uint32_t)(high - low));
    begin(96, 4);
    bits(0, 1, !capturing && (!isTriangles || command->culls != 0x404)); bits(1, 1, !capturing && (!isTriangles || command->culls != 0x405)); bits(2, 1, command->front == 0x900); bits(3, 1, command->offsets && isTriangles); bits(6, 2, pass.samples > 1);
    int isTested = command->depth.name && command->depthFunction;
    bits(12, 3, isTested ? testOf(command->depthFunction) : Always); bits(15, 1, isTested && command->writesDepth);
    bits(18, 1, command->hasStencil != 0); bits(19, 1, command->blends != 0); bits(22, 2, command->fromZero ? 2 : 1);     // what is cut off at which depth
    if (command->offsets && isTriangles) { begin(106, 9); bits(0, 16, bitsOf(command->offsetFactor) >> 16); bits(16, 16, bitsOf(command->offsetUnits) >> 16); }
    begin(104, 5); number(0, 1);
    begin(105, 5); number(0, 1);
    begin(110, 9); number(0, scale[0] * 64); number(32, scale[1] * 64);
    begin(111, 9); number(0, scale[2]); number(32, scale[3]);
    begin(109, 9); number(0, leastOf(command->depthRange[0], command->depthRange[1])); number(32, mostOf(command->depthRange[0], command->depthRange[1]));
    begin(108, 9);
    putMiddle(scale[4], &fine, &coarse); bits(0, 22, fine); bits(22, 10, coarse);
    putMiddle(scale[5], &fine, &coarse); bits(32, 22, fine); bits(54, 10, coarse);
    begin(83, 2); bits(0, 8, command->blends ? 255 : 0);
    if (command->blends) {
        uint32_t color = equationOf(command->blendEquation[0]), alpha = equationOf(command->blendEquation[1]);
        begin(84, 5);
        bits(0, 4, alpha); bits(4, 4, alpha > 2 ? 1 : factorOf(command->blendFrom[1])); bits(8, 4, alpha > 2 ? 1 : factorOf(command->blendTo[1]));
        bits(12, 4, color); bits(16, 4, color > 2 ? 1 : factorOf(command->blendFrom[0])); bits(20, 4, color > 2 ? 1 : factorOf(command->blendTo[0]));
        bits(24, 8, 255);
        begin(86, 9); for (uint32_t channel = 0; channel < 4; channel++) bits(channel * 16, 16, floatToHalf(command->blendColor[channel]) & 0xFFFF);
    }
    begin(87, 5); bits(0, 32, ~command->colorMask);
    if (command->hasStencil) { putStencil(&command->stencils[0], 0); putStencil(&command->stencils[1], 1); }
    int hasFlat = 0;
    for (uint32_t group = 0; group * 24 < MOST_LINKS; group++) {
        uint32_t flat = 0;
        for (int link = 0; link < 24 && (int)group * 24 + link < linkCount; link++) flat |= (uint32_t)program->flat[group * 24 + (uint32_t)link] << link;
        if (!flat) continue;
        begin(98, 5); bits(0, 4, group); bits(4, 2, hasFlat || !group ? 0 : 1); bits(6, 2, hasFlat ? 0 : 1); bits(8, 24, flat);
        hasFlat = 1;
    }
    if (!hasFlat) begin(97, 1);
    // A tile begins with what the one before ended with. So the first drawing always says it, if only that nobody counts.
    if (counted != pass.counting || !pass.drawCount) {
        Named *count = thingOf(counted, CountThing);
        begin(92, 5); bits(0, 32, count ? count->counts->block.address + count->place : 0);
        pass.counting = counted;
        if (count) { count->madeIn = pass.number; pass.hasCounts = 1; }
    }
    begin(99, 1);
    begin(88, 1);
    if (capturing) putCaptures(); else begin(74, 2);
    begin(91, 5); bits(0, 4, 15); bits(16, 16, bitsOf(1) >> 16);
    begin(71, 2);
    for (uint32_t which = 0; which < 2; which++) { uint32_t batches = 16 / sizes[1 - which]; bits(which * 4, 4, most(2, least(4, batches ? batches - 1 : 0))); }
    begin(64, 5); bits(0, 32, recordAddress | (uint32_t)attributeCount);
    if (command->elements) {
        const Block *buffer = &thingOf(command->elements, BufferThing)->buffer;
        uint32_t type = command->elementType == GL_UNSIGNED_BYTE ? 0 : command->elementType == GL_UNSIGNED_SHORT ? 1 : 2;
        begin(44, 9); bits(0, 32, buffer->address); bits(32, 32, buffer->byteCount - BEHIND);
        begin(isInstanced ? 34 : 32, isInstanced ? 14 : 10);
        bits(0, 6, command->mode); bits(6, 2, type); bits(8, 31, command->count); bits(39, 1, command->breaks != 0);
        if (isInstanced) bits(40, 32, command->copies);
        bits(isInstanced ? 72 : 40, 32, command->elementOffset);
    } else {
        begin(isInstanced ? 38 : 36, isInstanced ? 14 : 10);
        bits(0, 8, command->mode); bits(8, 32, command->count);
        if (isInstanced) bits(40, 32, command->copies);
        bits(isInstanced ? 72 : 40, 32, command->first);
    }
    if (capturing) { begin(31, 1); begin(74, 2); }      // so that all of it is in the buffers
    pass.drawCount++;
    return 1;
}

// What corners give to buffers is written while they are sorted. So they are drawn into a small picture that nobody looks at, and none is seen.
static int capture(const FacetCaptureCommand *command, Program *program, const uint32_t *uniforms, const uint32_t *same) {
    static Texture *aim;
    static FacetDrawCommand made;
    int count = 0;
    uint64_t corners = (uint64_t)command->count * command->copies;
    if (!corners || corners > 1u << 28) return 0;
    for (int part = 0; part < FACET_CAPTURES; part++) {
        const FacetStorage *to = &command->parts[part];
        const Named *buffer = thingOf(to->buffer, BufferThing);
        uint32_t words = command->partWords[part];
        if (!words) continue;
        if (words > FACET_CAPTURED_WORDS - (uint32_t)count || !buffer || !buffer->buffer.address || to->offset % 4 || to->offset > buffer->buffer.byteCount - BEHIND || to->byteCount > buffer->buffer.byteCount - BEHIND - to->offset || to->byteCount != corners * words * 4) return 0;
        count += (int)words;
    }
    if (!count || count > CAPTURED_MOST) return 0;
    for (int word = 0; word < count; word++) if (command->outputs[word] < -1 || command->outputs[word] >= program->shaders[0].registerCount) return 0;
    if (program->capturedCount != count || memcmp(program->captured, command->outputs, (size_t)count * sizeof command->outputs[0])) {
        if (program->capturedCount) forgetVariants(program);        // it was another way before
        program->capturedCount = count;
        memcpy(program->captured, command->outputs, (size_t)count * sizeof command->outputs[0]);
    }
    if (!aim) {
        Texture *own = calloc(1, sizeof *own);
        if (!own) return 0;
        *own = (Texture){ .name = OWN_NAMES + CaptureTexture, .format = FacetBytes, .shape = FacetFlat, .width = 8, .height = 8, .depth = 1, .levels = 1, .samples = 1, .slices = 1 };
        own->layout = layoutTexture(8, 8, 1, 1, 1, 4, 0);
        own->block = takeBlock(own->layout.bytes);
        if (!own->block.address) { free(own); return 0; }
        aim = ownTextures[CaptureTexture] = own;
    }
    for (int part = 0; part < FACET_CAPTURES; part++) if (command->partWords[part]) {
        uint32_t name = command->parts[part].buffer;
        int isUsed = thingOf(name, BufferThing)->madeIn == pass.number;
        for (int index = 0; index < pass.inputCount && index < PASS_INPUTS; index++) isUsed |= pass.inputs[index] == name;
        if ((pass.isOpen && (isUsed || pass.inputCount > PASS_INPUTS) && !endPass(0)) || !beforeChange(name)) return 0;
    }
    memset(&made, 0, sizeof made);
    made.mode = GL_POINTS; made.first = command->first; made.count = command->count; made.copies = command->copies;
    made.viewport[2] = made.viewport[3] = made.area[2] = made.area[3] = 8;
    made.front = 0x901; made.depthRange[1] = 1;
    made.colors[0].name = OWN_NAMES + CaptureTexture;
    memcpy(made.attributes, command->attributes, sizeof made.attributes);
    memcpy(made.textures[0], command->textures, sizeof made.textures[0]);
    static const uint32_t nothing[4];
    const uint32_t *const numbers[2][2] = { { uniforms, nothing }, { same, nothing } };
    nextCount = 0;
    capturing = command;
    int isDone = draw(&made, program, numbers[0], numbers[1]);
    capturing = NULL;
    if (!isDone) return 0;
    pass.clears[0].what = 1;            // its colors are neither brought nor kept
    pass.drops |= 1;
    pass.needsEarlier = 1;              // corners of what is still drawn may read what is written here
    for (int part = 0; part < FACET_CAPTURES; part++) if (command->partWords[part]) thingOf(command->parts[part].buffer, BufferThing)->madeIn = pass.number;
    return 1;
}

// MARK: - Calculating

static int keepAside(const GpuCode *code) { return !code->usesAside || growBlock(&asideBlock, GPU_ASIDE_BYTES); }

static int makeKernel(const FacetKernelCommand *command, const uint8_t *work, uint32_t room) {
    Named *thing = placeFor(command->name);
    Program *made = calloc(1, sizeof *made);
    if (!thing || !made || !readShaderOf(made, 0, &command->shader, work, room) || command->sharedWords > FACET_SHARED_WORDS || command->storageCount > FACET_STORAGES) { if (made) freeProgram(made); return 0; }
    Shader *shader = &made->shaders[0];
    shader->isCompute = 1;
    shader->isThere = command->isThere;
    shader->sharedWords = (int)command->sharedWords;
    shader->storageCount = (int)command->storageCount;
    for (int axis = 0; axis < 3; axis++) {
        shader->group[axis] = command->group[axis]; shader->inGroup[axis] = command->inGroup[axis]; shader->groupCounts[axis] = command->groupCounts[axis];
        shader->groupSize[axis] = command->groupSize[axis] && command->groupSize[axis] <= FACET_LARGEST_GROUP ? (int)command->groupSize[axis] : FACET_LARGEST_GROUP;
    }
    made->kernel = translateKernel(shader);
    if (!made->kernel.problem) made->kernelBlock = takeBlock((uint32_t)made->kernel.wordCount * 8 + 256);      // it reads ahead
    if (made->kernel.problem || !made->kernelBlock.address || !putMemory(made->kernelBlock.address, made->kernel.words, (uint32_t)made->kernel.wordCount * 8, 0)) { freeProgram(made); return 0; }
    *thing = (Named){ .kind = ProgramThing, .program = made };
    return 1;
}

#define BUNDLES 16u                     // of groups, that are at it at the same time
// How many groups go together in one: the lanes of the processors should all have something to do. Those that wait for each other have to be there at the same time.
static uint32_t groupsTogether(const GpuCode *code, uint32_t size, uint32_t count) {
    uint32_t most = size, best = 1, left = 16;
    if (code->hasBarrier && most > (code->isFourWay ? 24 : 12)) most = code->isFourWay ? 24 : 12;
    most = most * 16 / size;
    for (uint32_t together = 1; together <= most && together <= 16 && together <= count; together++) {
        uint32_t unused = (16 - together * size % 16) % 16;
        if (unused < left) { best = together; left = unused; }
    }
    return best;
}

static int describeImage(const FacetImage *image, const TextureUse *use, uint32_t *state, int size[3]) {
    const Texture *texture = textureOf(image->name);
    uint32_t words[6];
    size[0] = size[1] = size[2] = 0;
    if (!image->name) { // nothing is inside of it
        GpuLayout layout = layoutTexture(1, 1, 1, use->shape == SamplerCube ? 6 : 1, 1, 16, 0);
        layout.level[0].offset = 0;
        describeTexture(&layout, emptyTexture(0, 1), GpuWords, 0, 0, 0, words);
    } else {
        if (!texture || image->level >= (uint32_t)texture->levels || texture->samples > 1 || isDepth(texture) || texture->format == FacetCurvedBytes || (use->kind == LookPut && formats[texture->format].format != gpuImageFormat(use->format))) return 0;
        int isLayers = texture->shape != FacetFlat, isWhole = use->shape != SamplerFlat;
        if (isWhole != (isLayers && image->isLayered) || (isWhole && texture->shape != (int)use->shape) || (texture->shape == FacetDeep && !isWhole) || (!isWhole && image->layer >= (uint32_t)texture->slices)) return 0;
        GpuLayout layout = texture->layout;
        uint32_t address = texture->block.address;
        if (!isWhole) { address += image->layer * layout.stride; layout.slices = 1; }
        size[0] = smaller(texture->width, image->level); size[1] = smaller(texture->height, image->level); size[2] = !isWhole ? 1 : texture->shape == FacetDeep ? smaller(texture->depth, image->level) : texture->slices;
        describeTexture(&layout, address, formats[texture->format].format, 0, (int)image->level, (int)image->level, words);
    }
    *state = putData(words, sizeof words, 32);
    return 1;
}

static int compute(const FacetComputeCommand *command, const uint8_t *work, uint32_t room) {
    static Block sharedBlock;
    static int imageSizes[64][3];
    Named *thing = thingOf(command->program, ProgramThing);
    if (!thing || !thing->program->kernelBlock.address) return 0;
    Program *program = thing->program;
    const Shader *shader = &program->shaders[0];
    const GpuCode *code = &program->kernel;
    uint32_t size = (uint32_t)(shader->groupSize[0] * shader->groupSize[1] * shader->groupSize[2]), looks[64][2], places = 1u << (16 - gpuGroupBits(shader));
    if (places > BUNDLES * 16) places = BUNDLES * 16;
    uint64_t groups = (uint64_t)command->counts[0] * command->counts[1] * command->counts[2];
    if (!groups) return 1;
    if (command->counts[0] > 65535 || command->counts[1] > 65535 || command->counts[2] > 65535 || groups * size > 0xFFFFFFFF) return 0;
    if (!isInWork((int32_t)command->uniforms, (size_t)shader->uniformWords * 4, room) || !isInWork((int32_t)command->same, (size_t)shader->sameCount * 4, room)) return 0;
    if ((pass.isOpen && !endPass(0)) || !drawAllHeld()) return 0;       // something may still look at what is changed here
    Calculation calculation = { .command = command, .imageSizes = (const int (*)[3])imageSizes };
    if (!keepAside(code) || (shader->sharedWords && !growBlock(&sharedBlock, (uint32_t)shader->sharedWords * 4 * places))) return 0;
    for (int index = 0; index < shader->textureCount; index++) applyClears(isImageLook(shader->textures[index].kind) ? command->images[program->units[0][index]].name : command->textures[program->units[0][index]].name);
    if (!waitForAll()) return 0;
    static const uint32_t nothing[4];
    calculation.nothing = putData(nothing, 16, 16);
    calculation.storages[SHADER_SHARED] = sharedBlock.address; calculation.words[SHADER_SHARED] = (uint32_t)shader->sharedWords;
    int isRight = 1;
    for (int index = 0; index < FACET_STORAGES; index++) {
        const FacetStorage *storage = &command->storages[index];
        const Named *buffer = thingOf(storage->buffer, BufferThing);
        if (!storage->buffer) { calculation.storages[index] = calculation.nothing; continue; }
        if (!buffer || !buffer->buffer.address || storage->offset % 4 || storage->offset > buffer->buffer.byteCount - BEHIND || storage->byteCount > buffer->buffer.byteCount - BEHIND - storage->offset) { isRight = 0; break; }
        calculation.storages[index] = buffer->buffer.address + storage->offset;
        calculation.words[index] = storage->byteCount / 4;
    }
    for (int index = 0; index < shader->textureCount && isRight; index++) {
        const TextureUse *use = &shader->textures[index];
        int unit = program->units[0][index];
        if (isImageLook(use->kind)) isRight = describeImage(&command->images[unit], use, &looks[index][0], imageSizes[index]);
        else if ((isRight = canLook(&command->textures[unit], use))) describeLook(&command->textures[unit], use, &looks[index][0], &looks[index][1]);
    }
    uint32_t together = groupsTogether(code, size, groups < 16 ? (uint32_t)groups : 16), batches = (together * size + 15) / 16, rest = (uint32_t)(groups % together);
    GpuOrder order = { .kind = GpuCompute, .sortStart = command->counts[0] << 16, .sortEnd = command->counts[1] << 16, .tiles = command->counts[2] << 16,
        .tilesBytes = (together & 15) << 8 | (batches - 1) << 12 | (size & 255) | (BUNDLES - 1) << 20, .states = batches * (uint32_t)(groups / together) + (rest * size + 15) / 16,
        .listStart = program->kernelBlock.address | (uint32_t)code->isFourWay | (code->isInParts ? 0 : 2) };
    if (isRight) {
        order.listEnd = putNumbers(code, program, 0, command->textures, NULL, (const uint32_t *)(const void *)(work + command->uniforms), (const uint32_t *)(const void *)(work + command->same), (const uint32_t (*)[2])looks, &calculation);
        isRight = putMemory(addressOf(dataStart), draft + dataStart, dataEnd - dataStart, 0);
        memcpy(order.settles, written, (size_t)writtenCount * sizeof written[0]);
        writtenCount = 0;
        if (isRight && !give(&order)) { hasFailed = 1; isRight = 0; }
    }
    dropDraft();
    return isRight;
}

static int takeBuffer(const FacetTakeBufferCommand *command, uint8_t *bytes) {
    const Named *thing = thingOf(command->name, BufferThing);
    if (!thing || !thing->buffer.address || command->offset > thing->buffer.byteCount - BEHIND || command->byteCount > thing->buffer.byteCount - BEHIND - command->offset) return 0;
    if (pass.isOpen && thing->madeIn == pass.number && !endPass(0)) return 0;
    return takeMemory(thing->buffer.address + command->offset, bytes, command->byteCount);
}

// MARK: - Clearing a part of a picture, or not all its channels: a triangle over all of it

static Program *clearingProgram(int isWhole) {
    static Program *made[2];
    static const char corners[] = "#version 300 es\nuniform highp float depth; void main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, depth, 1.0); }";
    static const char *const pixels[2] = { "#version 300 es\nuniform highp vec4 c; layout(location = 0) out highp vec4 o; void main() { o = c; }", "#version 300 es\nuniform highp ivec4 c; layout(location = 0) out highp ivec4 o; void main() { o = c; }" };
    if (made[isWhole]) return made[isWhole];
    Program *program = calloc(1, sizeof *program);
    Shader *read[2] = { readShader(corners, 0, 1), readShader(pixels[isWhole], 1, 1) };
    if (!program || read[0]->problem || read[1]->problem) { free(program); return NULL; }
    for (int side = 0; side < 2; side++) program->shaders[side] = *read[side];
    program->flat = calloc(MOST_LINKS, 1);
    made[isWhole] = program;
    return program;
}

static int clearPart(const FacetClearCommand *command, const Texture *texture, Target target, const int area[4]) {
    int width = smaller(texture->width, target.level), height = smaller(texture->height, target.level), isWhole = texture->format == FacetWholes;
    Program *program = clearingProgram(isWhole);
    if (!program) return 0;
    float depth = (command->depth > 0 ? command->depth < 1 ? command->depth : 1 : 0) * 2 - 1;
    const uint32_t cornerUniforms[1] = { bitsOf(depth) }, *uniforms[2] = { cornerUniforms, command->color }, *same[2];
    Word *numbers[2];
    for (int side = 0; side < 2; side++) {
        const Shader *shader = &program->shaders[side];
        Word (*registers)[LANES] = calloc((size_t)shader->registerCount + 1, sizeof *registers);
        numbers[side] = calloc((size_t)shader->sameCount + 1, sizeof(Word));
        if (!registers || !numbers[side]) { free(registers); return 0; }
        prepareShader(shader, (const Word *)(const void *)uniforms[side], numbers[side], registers);
        same[side] = &numbers[side][0].u;
        free(registers);
    }
    static FacetDrawCommand made;
    memset(&made, 0, sizeof made);
    made.mode = GL_TRIANGLES; made.count = 3; made.copies = 1; made.front = 0x901; made.depthRange[1] = 1;
    made.viewport[2] = width; made.viewport[3] = height;
    memcpy(made.area, area, sizeof made.area);
    if (command->what & 1) { made.colors[0] = command->target; made.colorMask = command->mask & 15; }
    else {
        made.depth = command->target;
        made.depthFunction = command->what & 2 ? GL_ALWAYS : 0;
        made.writesDepth = 1;
        if (command->what & 4 && texture->format == FacetDepthStencil) {
            made.stencil = command->target;
            made.hasStencil = 1;
            for (int side = 0; side < 2; side++) made.stencils[side] = (FacetStencil){ GL_ALWAYS, command->stencil & 255, 255, command->stencilMask & 255, 0x1E01, 0x1E01, 0x1E01 };
        }
    }
    int isDone = draw(&made, program, uniforms, same);
    free(numbers[0]);
    free(numbers[1]);
    return isDone;
}

static int clear(const FacetClearCommand *command) {
    Target target = targetOf(command->target);
    Texture *texture = textureOf(target.name);
    if (!isTarget(target, texture) || isDepth(texture) != ((command->what & 6) != 0)) return 0;
    int width = smaller(texture->width, target.level), height = smaller(texture->height, target.level), area[4];
    memcpy(area, command->area, sizeof area);
    if (area[0] < 0) area[0] = 0;
    if (area[1] < 0) area[1] = 0;
    if (area[2] > width) area[2] = width;
    if (area[3] > height) area[3] = height;
    if (area[0] >= area[2] || area[1] >= area[3]) return 1;
    int isWhole = !area[0] && !area[1] && area[2] == width && area[3] == height;
    if (!isWhole || (command->what & 1 && (command->mask & 15) != 15) || (command->what & 4 && (command->stencilMask & 255) != 255)) return clearPart(command, texture, target, area);
    if (isUsedByPass(target.name) && !endPass(0)) return 0;
    int all = command->what & 1 ? 1 : texture->format == FacetDepthStencil ? 6 : 2;
    if (((int)command->what & all) == all && texture->levels == 1 && texture->slices == 1) {
        if (texture->isUnread && texture->idle < PATIENCE) texture->idle++;
        texture->isUnread = 0;
        leaveHeld(target.name);
    }
    Clear made = takeClear(target);
    if (clearCount == CLEARS) applyClear(clears[0].target);
    made.target = target;
    made.what |= (int)command->what;
    if (command->what & 1) memcpy(made.color, command->color, sizeof made.color);
    if (command->what & 2) made.depth = command->depth > 0 ? command->depth < 1 ? command->depth : 1 : 0;
    if (command->what & 4) made.stencil = command->stencil & 255;
    clears[clearCount++] = made;
    return 1;
}

// MARK: - A canvas on what is behind it, straight into the memory of a window


enum { ShowsStretched = 1, ShowsSimple = 2, ShowsBare = 4 };     // Stretched: it has fewer pixels than are shown of it; Simple: it is all there is, but for one color behind it and what is above it; Bare: of such a one, where nothing is above it
static Program *showingProgram(int kind) {
    static Program *programs[8];
    static const char corners[] = "#version 300 es\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }";
    static const char pixels[] = "precision highp float; precision highp int; uniform highp sampler2D canvas; uniform highp sampler2D ground; uniform highp sampler2D over; uniform ivec4 places, clip, how, above; out vec4 o;\n"
        "void main() { ivec2 at = ivec2(gl_FragCoord.xy), p = at + places.xy; vec3 color = vec3(0.0); if (how.w == 0) color = texelFetch(ground, at + places.zw, 0).gba;\n"
        "if (at.x >= clip.x && at.y >= clip.y && at.x < clip.z && at.y < clip.w && p.x >= 0 && p.y >= 0 && p.x < how.x && p.y < how.y) { p.y = how.y - 1 - p.y; vec4 own;\n"
        "own = STRETCHED ? texture(canvas, (vec2(p) + 0.5) / vec2(how.xy)) : texelFetch(canvas, p, 0);\n"
        "if ((how.z & 1) == 0) own.a = 1.0; if ((how.z & 2) == 0) own.rgb *= own.a; own.rgb = min(own.rgb, vec3(own.a)); color = own.rgb + color * (1.0 - own.a); }\n"
        "if (above.x != 0) { vec4 more = texelFetch(over, at + above.yz, 0); color = more.bgr + color * (1.0 - more.a); } o = vec4(color, 1.0); }";     // it would be brighter than it can be
    // The same for what is mostly shown, with two looks for each pixel, not three.
    static const char simple[] = "precision highp float; precision highp int; uniform highp sampler2D canvas; uniform highp sampler2D over; uniform ivec4 places, how, above; uniform vec4 plain, size; out vec4 o;\n"
        "void main() { ivec2 at = ivec2(gl_FragCoord.xy), p = ivec2(at.x + places.x, how.y - 1 - at.y - places.y); vec4 own = STRETCHED ? texture(canvas, (vec2(p) + 0.5) * size.xy) : texelFetch(canvas, p, 0), more = COVERED ? texelFetch(over, at + above.yz, 0) : vec4(0.0); own.a = max(own.a, plain.w);\n"
        "o = vec4(more.bgr + (min(own.rgb, vec3(own.a)) + plain.rgb * (1.0 - own.a)) * (1.0 - more.a), 1.0); }";
    if (programs[kind]) return programs[kind];
    static char text[sizeof pixels + 64];
    snprintf(text, sizeof text, "#version 300 es\n#define STRETCHED %s\n#define COVERED %s\n%s", kind & ShowsStretched ? "true" : "false", kind & ShowsBare ? "false" : "true", kind & ShowsSimple ? simple : pixels);
    Program *program = calloc(1, sizeof *program);
    Shader *read[2] = { readShader(corners, 0, 1), readShader(text, 1, 1) };
    if (!program || read[0]->problem || read[1]->problem) { free(program); return NULL; }
    for (int side = 0; side < 2; side++) program->shaders[side] = *read[side];
    for (const ShaderField *field = read[1]->uniforms; field; field = field->next) for (int index = 0; index < read[1]->textureCount; index++) if (read[1]->textures[index].slot == field->slot) program->units[1][index] = strcmp(field->name, "ground") == 0 ? 1 : strcmp(field->name, "over") == 0 ? 2 : 0;
    program->flat = calloc(MOST_LINKS, 1);
    return programs[kind] = program;
}

// The next picture goes to the program's own memory from there on.
static void aimAt(const uint8_t *first, uint32_t rowBytes, uint32_t byteCount, int height) {
    for (uint32_t byte = 0; byte < byteCount; byte += GPU_PAGE) (void)*(const volatile uint8_t *)(first + byte);      // so that all of its pages are there
    (void)*(const volatile uint8_t *)(first + byteCount - 1);
    pictureGoes.rowBytes = rowBytes;
    pictureGoes.isWindow = 1;
    pictureGoes.height = height;
    pictureGoes.aim = (uint32_t)(uintptr_t)first;
    pictureGoes.aimBytes = byteCount;
    pictureGoes.address = GPU_AIM + pictureGoes.aim % GPU_PAGE;
}

static int drawOver(const uint32_t *const uniformValues, Program *program, FacetDrawCommand *made);

// The canvas in the pass that is open gets what is behind it, of one color, and hides everything from then on: a window's pixels do.
static int finishCanvas(const FacetCanvasCommand *command, const Texture *canvas, const uint8_t *behind) {
    static Program *program;
    static const char corners[] = "#version 300 es\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }";
    static const char pixels[] = "#version 300 es\nprecision highp float; uniform vec4 color; out vec4 o; void main() { o = color; }";
    if (!program) {
        Shader *read[2] = { readShader(corners, 0, 1), readShader(pixels, 1, 1) };
        if (read[0]->problem || read[1]->problem || !(program = calloc(1, sizeof *program))) return 0;
        for (int side = 0; side < 2; side++) program->shaders[side] = *read[side];
        program->flat = calloc(MOST_LINKS, 1);
    }
    static FacetDrawCommand made;
    memset(&made, 0, sizeof made);
    made.mode = GL_TRIANGLES; made.count = 3; made.copies = 1; made.front = 0x901; made.depthRange[1] = 1;
    made.viewport[2] = made.area[2] = canvas->width; made.viewport[3] = made.area[3] = canvas->height;
    made.colors[0].name = command->name;
    made.depth = (FacetTarget){ pass.targets.depth.name, pass.targets.depth.slice, pass.targets.depth.level };
    made.colorMask = behind ? 15 : 8;
    if (behind) {
        made.blends = 1;
        for (int which = 0; which < 2; which++) { made.blendEquation[which] = 0x8006; made.blendFrom[which] = 0x305; made.blendTo[which] = 1; }       // as much of it as can be seen through
    }
    uint32_t color[4] = { bitsOf(behind ? behind[1] / 255.0f : 0), bitsOf(behind ? behind[2] / 255.0f : 0), bitsOf(behind ? behind[3] / 255.0f : 0), bitsOf(1) };
    return drawOver(color, program, &made);
}

static int drawOver(const uint32_t *const uniformValues, Program *program, FacetDrawCommand *made) { // of programs with one uniform, a vec4 for the pixels
    uint32_t uniformWords[4] = { 0 }, nothing[1] = { 0 };
    const uint32_t *uniforms[2] = { nothing, uniformWords }, *same[2];
    Word *numbers[2] = { NULL, NULL };
    memcpy(uniformWords, uniformValues, 16);
    for (int side = 0; side < 2; side++) {
        const Shader *one = &program->shaders[side];
        Word (*registers)[LANES] = calloc((size_t)one->registerCount + 1, sizeof *registers);
        numbers[side] = calloc((size_t)one->sameCount + 1, sizeof(Word));
        if (registers && numbers[side]) prepareShader(one, (const Word *)(const void *)uniforms[side], numbers[side], registers);
        same[side] = (const uint32_t *)(const void *)numbers[side];
        free(registers);
    }
    int isDone = numbers[0] && numbers[1] && program->shaders[1].uniformWords == 4 && draw(made, program, uniforms, same);
    free(numbers[0]);
    free(numbers[1]);
    return isDone;
}

typedef struct { int32_t whole[4][4]; float parts[2][4]; } Showing;    // the numbers of showingProgram's: places, clip, how, above; plain, size
#define SHOWING_PARTS 256

static int drawShowing(Program *program, const Showing *showing, FacetDrawCommand *made, int32_t (*areas)[4], int count) {
    static const char *const names[6] = { "places", "clip", "how", "above", "plain", "size" };
    const Shader *shader = &program->shaders[1];
    uint32_t uniformWords[64] = { 0 }, nothing[1] = { 0 };
    if (shader->uniformWords > 64) return 0;
    for (const ShaderField *field = shader->uniforms; field; field = field->next) for (int which = 0; which < 6; which++) if (strcmp(field->name, names[which]) == 0) memcpy(uniformWords + field->slot, which < 4 ? (const void *)showing->whole[which] : showing->parts[which - 4], 16);
    const uint32_t *uniforms[2] = { nothing, uniformWords }, *same[2];
    Word *numbers[2] = { NULL, NULL };
    for (int side = 0; side < 2; side++) {
        const Shader *one = &program->shaders[side];
        Word (*registers)[LANES] = calloc((size_t)one->registerCount + 1, sizeof *registers);
        numbers[side] = calloc((size_t)one->sameCount + 1, sizeof(Word));
        if (registers && numbers[side]) prepareShader(one, (const Word *)(const void *)uniforms[side], numbers[side], registers);
        same[side] = (const uint32_t *)(const void *)numbers[side];
        free(registers);
    }
    int isDone = numbers[0] && numbers[1];
    for (int index = 0; index < count && isDone; index++) { memcpy(made->area, areas[index], sizeof made->area); isDone = draw(made, program, uniforms, same); }
    free(numbers[0]);
    free(numbers[1]);
    return isDone;
}

// Cuts the window's part into rectangles, without anything above the canvas or with something. 0: they are too many.
static int findCovered(const FacetCanvasCommand *command, int32_t (*areas)[SHOWING_PARTS][4], int counts[2]) {
    int left = (int)(command->overPlace & 0xFFFF), top = (int)(command->overPlace >> 16), right = left + (int)command->width, bottom = top + (int)command->height;
    const uint8_t (*cells)[OVER_CELLS] = ownHost->overCells;
    counts[0] = counts[1] = 0;
    if (right > OVER_CELLS * OVER_CELL || bottom > OVER_CELLS * OVER_CELL) return 0;
    for (int row = top / OVER_CELL, below; row * OVER_CELL < bottom; row = below) {
        for (below = row + 1; below * OVER_CELL < bottom && memcmp(cells[below], cells[row], OVER_CELLS) == 0;) below++;
        for (int column = left / OVER_CELL, next; column * OVER_CELL < right; column = next) {
            int isCovered = cells[row][column];
            for (next = column + 1; next * OVER_CELL < right && cells[row][next] == isCovered;) next++;
            if (counts[isCovered] == SHOWING_PARTS) return 0;
            int32_t *area = areas[isCovered][counts[isCovered]++];
            area[0] = (column * OVER_CELL > left ? column * OVER_CELL : left) - left; area[1] = (row * OVER_CELL > top ? row * OVER_CELL : top) - top;
            area[2] = (next * OVER_CELL < right ? next * OVER_CELL : right) - left; area[3] = (below * OVER_CELL < bottom ? below * OVER_CELL : bottom) - top;
        }
    }
    return 1;
}

static int showCanvas(const FacetCanvasCommand *command) {
    Texture *canvas = textureOf(command->name), *ground = textureOf(command->ground);
    int width = (int)command->shownWidth, height = (int)command->shownHeight, isStretched = canvas && (width != canvas->width || height != canvas->height);
    Program *program = showingProgram(isStretched);
    uint32_t rowBytes = command->rowPixels * 4, byteCount = rowBytes * (command->height - 1) + command->width * 4;
    // One that is shown smaller is made of what is fetched: a pixel would need more than the four that the GPU mixes.
    if (isStretched && (width < canvas->width || height < canvas->height || width > 4096 || height > 4096 || (command->hasAlpha && !command->isWeakened))) return 0;
    if (!program || !canvas || canvas->format != FacetBytes || canvas->shape != FacetFlat) return 0;
    int hidesGround = (!command->hasAlpha || canvas->isBlended) && command->clip[0] <= 0 && command->clip[1] <= 0 && command->clip[2] >= (int32_t)command->width && command->clip[3] >= (int32_t)command->height
        && command->canvasPlace[0] >= 0 && command->canvasPlace[1] >= 0 && command->canvasPlace[0] + (int32_t)command->width <= width && command->canvasPlace[1] + (int32_t)command->height <= height;
    if (command->ground || !hidesGround) { if (!ground || ground->format != FacetBytes || ground->shape != FacetFlat || ground->samples != 1) return 0; }
    if (!command->width || !command->height || command->width > 4096 || command->height > 4096 || command->rowPixels < command->width || command->rowPixels > 16384) return 0;
    if (ground && (command->groundPlace[0] < 0 || command->groundPlace[1] < 0 || (uint32_t)command->groundPlace[0] + command->width > (uint32_t)ground->width || (uint32_t)command->groundPlace[1] + command->height > (uint32_t)ground->height)) return 0;
    if (command->isAim ? !ownHost->aim || command->place > ownHost->aimBytes || byteCount > ownHost->aimBytes - command->place : !isInWork((int32_t)command->place, byteCount, FACET_LONGEST_WORK)) return 0;
    applyClears(command->name);
    applyClears(command->ground);
    Target target = { command->name, 0, 0 };
    int isDrawn = pass.isOpen && !joined.texture && isSame(pass.targets.colors[0], target);
    int isWhole = !isStretched && command->clip[0] <= 0 && command->clip[1] <= 0 && command->clip[2] >= canvas->width && command->clip[3] >= canvas->height && !command->canvasPlace[0] && !command->canvasPlace[1] && (int)command->width == canvas->width && (int)command->height == canvas->height;
    int isBlended = command->hasAlpha && command->isWeakened && command->isLast && ground && isPlain(ground);
    const Texture *over = command->overRow ? ownTextures[OverTexture] : NULL;
    if (command->overRow && (!over || (command->overPlace & 0xFFFF) + command->width > (uint32_t)over->width || (command->overPlace >> 16) + command->height > (uint32_t)over->height)) return 0;
    // What is over it does not get into the canvas itself, which may be shown again with something else there.
    int isStraight = !over && command->isAim && isWhole && (!command->hasAlpha || isBlended) && !(canvas->samples > 1 ? canvas->isJoined : !isDrawn);       // then the tiles go to the window
    canvas->isApart = over != NULL;
    if (canvas->samples > 1 && !canvas->isJoined) {
        if (!isDrawn) { Targets targets = { .colors = { target } }; if (!beginPass(&targets)) return 0; }
        if (isStraight && !finishCanvas(command, canvas, isBlended ? ground->plain : NULL)) return 0;
        if (!joinCanvas(canvas)) return 0;
        if (command->isLast) unwanted = canvas;
        if (isStraight) aimAt(ownHost->aim + command->place, rowBytes, byteCount, canvas->height);
        if (!endPass(isStraight)) return 0;
        canvas->isJoined = 1;
        canvas->isBlended = isStraight && isBlended;
        if (isStraight) return 1;
    } else if (isDrawn) {
        if (isStraight && !finishCanvas(command, canvas, isBlended ? ground->plain : NULL)) return 0;
        if (isStraight && isBlended) canvas->isBlended = 1;
        if (command->isLast) unwanted = canvas;
        if (isStraight) { aimAt(ownHost->aim + command->place, rowBytes, byteCount, canvas->height); return endPass(1); }
    }
    // What was not stored has to be drawn now: in the middle of the pass below it would end that, whose tiles have no memory of their own.
    if (!endPass(0) || !beforeLook(command->name) || !beforeLook(command->ground)) return 0;

    Texture **shown = &ownTextures[ShownTexture];       // only its size matters: what is drawn goes from the tiles to the window
    if (!*shown || (*shown)->width != (int)command->width || (*shown)->height != (int)command->height) {
        if (!*shown) *shown = calloc(1, sizeof **shown);
        if (!*shown) return 0;
        **shown = (Texture){ .name = OWN_NAMES + ShownTexture, .format = FacetBytes, .width = (int)command->width, .height = (int)command->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1 };
        (*shown)->layout = layoutTexture((*shown)->width, (*shown)->height, 1, 1, 1, 4, 0);
    }
    uint32_t canvasName = command->name;
    if (canvas->samples > 1) {
        static Texture joinedPicture;
        joinedPicture = (Texture){ .name = OWN_NAMES + SamplesTexture, .format = canvas->format, .width = canvas->width, .height = canvas->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1, .layout = canvas->joinedLayout, .block = canvas->joined };
        canvasName = joinedPicture.name;
        ownTextures[SamplesTexture] = &joinedPicture;
    }

    int coversAll = command->clip[0] <= 0 && command->clip[1] <= 0 && command->clip[2] >= (int32_t)command->width && command->clip[3] >= (int32_t)command->height
        && command->canvasPlace[0] >= 0 && command->canvasPlace[1] >= 0 && command->canvasPlace[0] + (int32_t)command->width <= width && command->canvasPlace[1] + (int32_t)command->height <= height;
    Program *simple = over && coversAll && (hidesGround || (ground && isPlain(ground))) && (!command->hasAlpha || command->isWeakened) ? showingProgram(ShowsSimple | isStretched) : NULL;
    if (simple) program = simple;
    const float behind[4] = { hidesGround ? 0 : ground->plain[1] / 255.0f, hidesGround ? 0 : ground->plain[2] / 255.0f, hidesGround ? 0 : ground->plain[3] / 255.0f, hidesGround }, size[4] = { 1.0f / width, 1.0f / height };
    const Showing showing = { { { command->canvasPlace[0], command->canvasPlace[1], command->groundPlace[0], command->groundPlace[1] }, { command->clip[0], command->clip[1], command->clip[2], command->clip[3] },
        { width, height, (command->hasAlpha && !canvas->isBlended) | (command->isWeakened != 0) << 1, hidesGround }, { over != NULL, (int32_t)(command->overPlace & 0xFFFF), (int32_t)(command->overPlace >> 16), 0 } },
        { { behind[0], behind[1], behind[2], behind[3] }, { size[0], size[1] } } };
    static FacetDrawCommand made;
    memset(&made, 0, sizeof made);
    made.mode = GL_TRIANGLES; made.count = 3; made.copies = 1; made.front = 0x901; made.depthRange[1] = 1; made.colorMask = 15;
    made.viewport[2] = made.area[2] = (int32_t)command->width; made.viewport[3] = made.area[3] = (int32_t)command->height;
    made.colors[0].name = OWN_NAMES + ShownTexture;
    for (int unit = 0; unit < 3; unit++) made.textures[1][unit] = (FacetTexture){ .name = unit == 2 ? over ? over->name : 0 : unit ? simple ? 0 : command->ground : canvasName, .minimum = GL_NEAREST, .magnified = GL_NEAREST, .wrap = { 0x812F, 0x812F, 0x812F } };
    if (isStretched) made.textures[1][0].minimum = made.textures[1][0].magnified = GL_LINEAR;
    static int32_t areas[2][SHOWING_PARTS][4];      // where nothing is above it, and where something can be
    int counts[2] = { 0, 1 };
    Program *bare = simple && ownHost->overCells ? showingProgram(ShowsBare | ShowsSimple | isStretched) : NULL;
    if (!bare || !findCovered(command, areas, counts)) { counts[0] = 0; counts[1] = 1; memcpy(areas[1][0], made.area, sizeof made.area); }
    Targets targets = { .colors = { { OWN_NAMES + ShownTexture, 0, 0 } } };
    int isDone = beginPass(&targets);
    pass.clears[0].what = 1;        // nothing of it is loaded: all of it is drawn
    isDone = isDone && (!counts[0] || drawShowing(bare, &showing, &made, areas[0], counts[0])) && (!counts[1] || drawShowing(program, &showing, &made, areas[1], counts[1]));
    if (!isDone) { pass.isOpen = 0; dropDraft(); return 0; }

    if (command->isAim) { aimAt(ownHost->aim + command->place, rowBytes, byteCount, 0); return endPass(1); }
    if (!growBlock(&pictureBlock, byteCount)) return 0;
    pictureGoes.address = pictureBlock.address; pictureGoes.rowBytes = rowBytes; pictureGoes.aim = pictureGoes.aimBytes = 0; pictureGoes.isWindow = 1; pictureGoes.height = 0;
    return endPass(1) && takeMemory(pictureBlock.address, work + command->place, byteCount);
}

// MARK: - From one picture to another

#define COPY_KINDS 18                   // how many of each: colors, whole numbers, depths; of one sample or four; enum FacetHow
static Program *copyingProgram(int kind) {
    static Program *made[COPY_KINDS];
    static const char corners[] = "#version 300 es\nvoid main() { gl_Position = vec4(gl_VertexID == 1 ? 3.0 : -1.0, gl_VertexID == 2 ? 3.0 : -1.0, 0.0, 1.0); }";
    static const char start[] = "#version 300 es\nprecision highp float; precision highp int; uniform highp %s from; uniform vec4 way; uniform ivec4 how;\n#define FOUR %s\n%s\n%s at(ivec2 p) { p = clamp(p, ivec2(0), how.xy - 1); %s }\nvoid main() { %s c; %s %s }";
    static const char *const ways[] = { "c = at(ivec2(way.xy + gl_FragCoord.xy * way.zw));",
        "vec2 p = way.xy + gl_FragCoord.xy * way.zw - 0.5, f = floor(p); ivec2 q = ivec2(f); f = p - f; c = mix(mix(at(q), at(q + ivec2(1, 0)), f.x), mix(at(q + ivec2(0, 1)), at(q + 1), f.x), f.y);",
        "ivec2 q = ivec2(gl_FragCoord.xy) * 2; c = (at(q) + at(q + ivec2(1, 0)) + at(q + ivec2(0, 1)) + at(q + 1)) * 0.25;" };
    if (made[kind]) return made[kind];
    int holds = kind / 6, hasSamples = kind / 3 % 2;
    char pixels[1600];
    const char *type = holds == 1 ? "ivec4" : "vec4", *one = "return texelFetch(from, p, 0);";
    if (hasSamples) one = holds ? "return texelFetch(from, p * 2, 0);" : "p *= 2; return (texelFetch(from, p, 0) + texelFetch(from, p + ivec2(1, 0), 0) + texelFetch(from, p + ivec2(0, 1), 0) + texelFetch(from, p + 1, 0)) * 0.25;";
    snprintf(pixels, sizeof pixels, start, holds == 1 ? "isampler2D" : "sampler2D", type, holds == 2 ? "" : holds ? "out ivec4 o;" : "out vec4 o;", type, one, type, ways[kind % 3],
        holds == 2 ? "gl_FragDepth = c.r;" : "o = FOUR(c.r, how.z > 1 ? c.g : FOUR(0).x, how.z > 2 ? c.b : FOUR(0).x, how.z > 3 ? c.a : FOUR(1).x);");
    Program *program = calloc(1, sizeof *program);
    Shader *read[2] = { readShader(corners, 0, 1), readShader(pixels, 1, 1) };
    if (!program || read[0]->problem || read[1]->problem) { free(program); return NULL; }
    for (int side = 0; side < 2; side++) program->shaders[side] = *read[side];
    program->flat = calloc(MOST_LINKS, 1);
    return made[kind] = program;
}

static int copyByDrawing(const Texture *source, const Texture *aim, const FacetCopyCommand *command);

static int copyPicture(const FacetCopyCommand *command) {
    Target from = targetOf(command->from), to = targetOf(command->to);
    const Texture *source = textureOf(from.name);
    Texture *aim = textureOf(to.name);
    if (from.name >= OWN_NAMES || to.name >= OWN_NAMES || !isTarget(from, source) || !isTarget(to, aim) || isSame(from, to) || source->shape == FacetDeep || isDepth(source) != isDepth(aim) || (source->format == FacetWholes) != (aim->format == FacetWholes) || command->how > FacetHalved) return 0;
    int width = smaller(source->width, from.level), height = smaller(source->height, from.level), aimWidth = smaller(aim->width, to.level), aimHeight = smaller(aim->height, to.level);
    int isAll = !command->area[0] && !command->area[1] && command->area[2] == aimWidth && command->area[3] == aimHeight;
    if (isAll && command->how == FacetNearest && source->samples > 1 && aim->samples == 1 && source->format == aim->format && (source->format == FacetBytes || source->format == FacetCurvedBytes || source->format == FacetHalves) && command->channels == 4
        && width == aimWidth && height == aimHeight && command->start[0] == 0 && command->start[1] == 0 && command->step[0] == 1 && command->step[1] == 1) { // the tiles can do that while they go into memory
        int which = 0;
        if (joined.texture && !endPass(0)) return 0;
        if (pass.isOpen && aim->lookedIn == pass.number && !endPass(0)) return 0;
        while (pass.isOpen && which < FACET_COLORS && !isSame(pass.targets.colors[which], from)) which++;
        if (!pass.isOpen || which == FACET_COLORS) { Targets targets = { .colors = { from } }; which = 0; if (!beginPass(&targets)) return 0; }
        if (!beforeChange(to.name)) return 0;
        takeClear(to);
        aim->drawnIn = pass.number;
        joined.texture = aim; joined.target = to; joined.from = which;
        return 1;                       // at the end of the pass: until then it may be said that nobody wants the samples
    }
    applyClear(from);
    if (isAll) takeClear(to);
    if (isUsedByPass(from.name) && !endPass(0)) return 0;
    if (!beforeLook(from.name)) return 0;
    if ((source->hasLost && !isDepth(source) && !restoreSamples(textureOf(from.name))) || (aim->hasLost && !isDepth(aim) && !restoreSamples(aim))) return 0;
    return copyByDrawing(source, aim, command);
}

// What is there need not be kept.
static int leaveTarget(const FacetUnwantedCommand *command) {
    Target target = targetOf(command->target);
    Texture *texture = textureOf(target.name);
    if (!isTarget(target, texture) || texture->levels != 1 || texture->slices != 1) return 1;
    for (int which = 0; which <= FACET_COLORS && pass.isOpen; which++) if (isSame(which < FACET_COLORS ? pass.targets.colors[which] : pass.targets.depth, target)) { pass.drops |= 1 << which; return 1; }
    if (isUsedByPass(target.name) && !endPass(0)) return 0;
    takeClear(target);
    leaveHeld(target.name);
    texture->hasLost = 1;
    return 1;
}

static int copyByDrawing(const Texture *source, const Texture *aim, const FacetCopyCommand *command) {
    Target from = targetOf(command->from), to = targetOf(command->to);
    int width = smaller(source->width, from.level), height = smaller(source->height, from.level), aimWidth = smaller(aim->width, to.level), aimHeight = smaller(aim->height, to.level);
    Program *program = copyingProgram((isDepth(source) ? 2 : source->format == FacetWholes) * 6 + (source->samples > 1) * 3 + (int)command->how);
    if (!program) return 0;
    static Texture own;                 // that side or layer alone, and of samples as pixels beside each other
    own = *source;
    own.name = OWN_NAMES + SourceTexture;
    own.shape = FacetFlat;
    own.slices = own.layout.slices = 1;
    own.block.address += from.slice * own.layout.stride;
    if (own.samples > 1) { own.width *= 2; own.height *= 2; own.samples = 1; }
    ownTextures[SourceTexture] = &own;

    const Shader *shader = &program->shaders[1];
    uint32_t uniformWords[16] = { 0 }, nothing[1] = { 0 };
    const uint32_t values[2][4] = { { bitsOf(command->start[0]), bitsOf(command->start[1]), bitsOf(command->step[0]), bitsOf(command->step[1]) }, { (uint32_t)width, (uint32_t)height, command->channels, 0 } };
    if (shader->uniformWords > 16) return 0;
    for (const ShaderField *field = shader->uniforms; field; field = field->next) for (int which = 0; which < 2; which++) if (strcmp(field->name, which ? "how" : "way") == 0) memcpy(uniformWords + field->slot, values[which], 16);
    const uint32_t *uniforms[2] = { nothing, uniformWords }, *same[2];
    Word *numbers[2] = { NULL, NULL };
    for (int side = 0; side < 2; side++) {
        const Shader *one = &program->shaders[side];
        Word (*registers)[LANES] = calloc((size_t)one->registerCount + 1, sizeof *registers);
        numbers[side] = calloc((size_t)one->sameCount + 1, sizeof(Word));
        if (registers && numbers[side]) prepareShader(one, (const Word *)(const void *)uniforms[side], numbers[side], registers);
        same[side] = (const uint32_t *)(const void *)numbers[side];
        free(registers);
    }
    static FacetDrawCommand made;
    memset(&made, 0, sizeof made);
    made.mode = GL_TRIANGLES; made.count = 3; made.copies = 1; made.front = 0x901; made.depthRange[1] = 1; made.colorMask = 15;
    made.viewport[2] = aimWidth; made.viewport[3] = aimHeight;
    memcpy(made.area, command->area, sizeof made.area);
    if (isDepth(aim)) { made.depth = command->to; made.depthFunction = GL_ALWAYS; made.writesDepth = 1; } else made.colors[0] = command->to;
    made.textures[1][0] = (FacetTexture){ .name = own.name, .minimum = GL_NEAREST, .magnified = GL_NEAREST, .wrap = { 0x812F, 0x812F, 0x812F }, .base = from.level, .last = from.level };
    int isDone = numbers[0] && numbers[1] && draw(&made, program, uniforms, same);
    free(numbers[0]);
    free(numbers[1]);
    return isDone;
}

// Somebody wants to go on with a canvas after it was shown: each sample is what they were together.
static int restoreSamples(Texture *texture) {
    if (!texture->joined.address) { texture->hasLost = 0; return 1; }       // nobody was to look at it any more
    Texture whole = { .format = texture->format, .width = texture->width, .height = texture->height, .depth = 1, .levels = 1, .samples = 1, .slices = 1, .layout = texture->joinedLayout, .block = texture->joined };
    FacetCopyCommand command = { .to = { texture->name, 0, 0 }, .area = { 0, 0, texture->width, texture->height }, .step = { 1, 1 }, .how = FacetNearest, .channels = 4 };
    isRestoring = 1;
    int isDone = copyByDrawing(&whole, texture, &command) && endPass(0);
    isRestoring = 0;
    return isDone;
}

// MARK: - The commands

#define WORK_BYTES FACET_LONGEST_WORK

static int makeState(const FacetStateCommand *command);
static int drawState(const FacetDrawStateCommand *own);
static FacetTargetsCommand setTargets;       // what the next prepared draws go into
static int perform(uint32_t kind, const void *bytes, uint32_t byteCount) {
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
    case FacetMakeKernel: return IS(FacetKernelCommand) && makeKernel(bytes, work, WORK_BYTES);
    case FacetCompute: return IS(FacetComputeCommand) && compute(bytes, work, WORK_BYTES);
    case FacetForgetBuffer: {
        Named *thing = IS(FacetForgetCommand) ? thingOf(((const FacetForgetCommand *)bytes)->name, BufferThing) : NULL;
        if (thing) { giveBlock(&thing->buffer); *thing = (Named){ .kind = NoThing }; }
        return 1;
    }
    case FacetMakeProgram: return IS(FacetProgramCommand) && makeProgram(bytes, work, WORK_BYTES);
    case FacetForgetProgram: {
        Named *thing = IS(FacetForgetCommand) ? thingOf(((const FacetForgetCommand *)bytes)->name, ProgramThing) : NULL;
        if (thing) { free(thing->program->shaders[1].outputRegisters); freeProgram(thing->program); *thing = (Named){ .kind = NoThing }; }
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
    case FacetCapture: {
        const FacetCaptureCommand *command = bytes;
        Named *thing = IS(FacetCaptureCommand) ? thingOf(command->program, ProgramThing) : NULL;
        if (!thing || !isInWork((int32_t)command->uniforms, (size_t)thing->program->shaders[0].uniformWords * 4, WORK_BYTES) || !isInWork((int32_t)command->same, (size_t)thing->program->shaders[0].sameCount * 4, WORK_BYTES)) return 0;
        return capture(command, thing->program, (const uint32_t *)(const void *)(work + command->uniforms), (const uint32_t *)(const void *)(work + command->same));
    }
    case FacetCountNext: return IS(FacetForgetCommand) && countNext(((const FacetForgetCommand *)bytes)->name);
    case FacetTakeCount: {
        const FacetTakeCountCommand *command = bytes;
        return IS(FacetTakeCountCommand) && isInWork((int32_t)command->place, 4, WORK_BYTES) && takeCount(command, work + command->place);
    }
    case FacetForgetCount: if (IS(FacetForgetCommand)) forgetCount(((const FacetForgetCommand *)bytes)->name); return 1;
    case FacetTakePicture: {
        const FacetPictureCommand *command = bytes;
        return IS(FacetPictureCommand) && command->place < WORK_BYTES && takePicture(command, work + command->place, WORK_BYTES - command->place);
    }
    case FacetCopy: return IS(FacetCopyCommand) && copyPicture(bytes);
    case FacetUnwanted: return IS(FacetUnwantedCommand) && leaveTarget(bytes);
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

// MARK: - Prepared draws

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

static uint8_t *makeOver(size_t byteCount) { CardHost *host = (CardHost *)ownHost; free(host->over); return host->over = calloc(1, byteCount); }

// Only a picture that is shown looks at it, and the last one is there by now. So this waits for nothing that is still being drawn.
static int putOver(int width, int height, const int part[4]) {
    int left = part[0] / 4 * 4, top = part[1] / 4 * 4, right = part[2], bottom = part[3];
    Texture **over = &ownTextures[OverTexture];
    if (lateBytes) awaitCanvas();
    if (*over && ((*over)->width != width || (*over)->height != height)) { giveBlock(&(*over)->block); free(*over); *over = NULL; }
    if (!*over) {
        Texture *made = calloc(1, sizeof *made);
        if (!made) return 0;
        *made = (Texture){ .name = OWN_NAMES + OverTexture, .format = FacetBytes, .shape = FacetFlat, .width = width, .height = height, .depth = 1, .levels = 1, .samples = 1, .slices = 1 };
        made->layout = layoutTexture(width, height, 1, 1, 1, 4, 0);
        made->block = takeBlock(made->layout.bytes);
        if (!made->block.address || !hereOf(made->block.address)) { giveBlock(&made->block); free(made); return 0; }
        *over = made;
        left = top = 0; right = width; bottom = height;
    }
    uint32_t address = (*over)->block.address + placeOfTexel(&(*over)->layout, 0, 0, 0, 0);
    uint8_t *there = hereOf(address);
    const uint32_t *pixels = (const uint32_t *)(const void *)ownHost->over;
    for (int y = top; y < bottom; y += 4) for (int x = left; x < right; x += 4) { // four by four pixels are together there
        uint8_t *to = there + (placeOfTexel(&(*over)->layout, 0, 0, x, y) - placeOfTexel(&(*over)->layout, 0, 0, 0, 0));
        size_t bytes = (size_t)(width - x < 4 ? width - x : 4) * 4;
        for (int row = 0; row < 4 && y + row < height; row++) memcpy(to + row * 16, pixels + (size_t)(y + row) * (size_t)width + x, bytes);
    }
    return noteWritten(address, (*over)->layout.level[0].sliceBytes);
}

// What showCanvas does first with a canvas that something is above, as soon as the scripts are done with it: the GPU draws it while
// the processor paints that.
static void beginCanvas(uint32_t name) {
    Texture *canvas = textureOf(name);
    if (!canvas || canvas->samples < 2 || canvas->isJoined || !canvas->isApart) return;
    applyClears(name);
    if (!pass.isOpen || joined.texture || !isSame(pass.targets.colors[0], (Target){ name, 0, 0 }) || !joinCanvas(canvas)) return;
    unwanted = canvas;
    if (!endPass(0)) return;
    canvas->isJoined = 1;
    canvas->isBlended = 0;
}

int openGpu(CardHost *host) {
    for (int index = 0; index < GPU_CONTEXTS && file < 0; index++) {
        char path[16] = "/dev/gpu0";
        path[8] = (char)('0' + index);
        file = open(path, O_RDWR | O_CLOEXEC);
        if (file < 0 && errno != EBUSY) return 0;
    }
    if (file < 0) return 0;
    work = calloc(1, WORK_BYTES);
    for (int which = 0; which < 2 && work; which++) {
        drafts[which] = takeBlock(DRAFT_ROOM);
        if (drafts[which].address) draftHere[which] = hereOf(drafts[which].address) ? hereOf(drafts[which].address) : malloc(DRAFT_ROOM);
    }
    draftBlock = drafts[0];
    draft = draftHere[0];
    if (!draft || !draftHere[1]) { close(file); file = -1; free(work); return 0; }
    ownHost = host;
    *host = (CardHost){ .aim = host->aim, .aimBytes = host->aimBytes, .memory = work, .size = WORK_BYTES, .open = host->open, .run = runCommands, .forget = host->forget, .isDirect = 1, .canCopy = 1, .canCount = 1, .awaitCanvas = awaitCanvas, .makeOver = makeOver, .putOver = putOver, .beginCanvas = beginCanvas, .canDraw = canDraw };
    return 1;
}
