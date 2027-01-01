// Facet3D (include/Facet3D.h): what a program says is kept as a list of Facet's commands and of draws; a thread of its own, one for all of
// the program's Facet3Ds, brings the lists to Facet. Only that thread has to do with cardHost, the shaders' compiler and what belongs to it.
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Facet3D.h"
#include "CardHost.h"
#include "FacetShader.h"

#define LISTS 3                     // one that is said, one that waits, one that is drawn
#define SURFACES 3                  // one that is shown, one that is finished, one that is drawn in
#define COMMAND_ROOM (1u << 20)     // at the start of the memory Facet sees; the rest is for what belongs to them
#define NONE 0xFFFFFFFFu
#define OWN_BLOCK F3_BLOCKS         // of a sorting program, after those of the description
#define ALL_BLOCKS (F3_BLOCKS + 1)
#define FOUND_TEXTURE (F3_TEXTURES - 1)     // the last one is its own, too
#define MOST_LAYERS 32

typedef struct { uint8_t *bytes; size_t length, room; } Arena;
typedef struct { uint32_t kind, size, commandBytes, payloadBytes; } Head;      // of an entry, which is a multiple of 8 bytes in all
enum { SaysCommand, SaysDraw, SaysForget };      // SaysCommand: one of Facet's as it is; with a payload its place is the last word. SaysForget: the same, and then the name is free and the thing with it

typedef struct { uint16_t to, from; uint8_t block; } WordMove;     // from: in words
typedef struct Program {
    uint32_t name;
    struct Program *sorting;                // the same, but only what is nearer than something; NULL: it was not asked for
    Shader *shaders[2];
    int *sources;
    uint8_t *isFlat;
    WordMove *moves[2];
    int moveCounts[2];
    Word *uniforms[2], *same[2];
    void *memory[2];
    uint8_t slots[2][FACET_TEXTURES];       // for each of a side's textures, 1 more than which of the draw's it is
    uint32_t blockBytes[ALL_BLOCKS];
} Program;
enum { Finds, Mixes, Ends, SORTING_PARTS };
typedef struct State { uint32_t name; Program *program; uint32_t strides[F3_STREAMS]; enum F3Mode mode; int streams; struct State *parts[SORTING_PARTS]; } State;     // streams: which it uses, a bit for each; parts: for f3Sort
typedef struct { uint32_t name; F3TextureDescription description; } Texture;
typedef struct { FacetDrawStateCommand command; State *state; uint32_t blocks[ALL_BLOCKS]; } DrawEntry;      // blocks: where in the list's, or NONE

typedef struct Work { struct Work *next; void (*run)(struct Work *work); int isDone; } Work;       // for the thread
typedef struct {
    Work work;
    Facet3D *space;
    Arena entries, blocks, stream;
    uint32_t streamName, draws, merged, refused;
    size_t last;                    // where the last draw is, if nothing else came after it; or its length
    uint32_t lastBlocks[F3_BLOCKS];
    int endsPicture;                // work.isDone: it is free
} List;

struct Facet3D {
    int width, height, scale;       // in pixels, but for scale
    unsigned options;
    uint32_t color, depth;          // the picture's own textures
    Surface surfaces[SURFACES];
    int shown, newest;              // of surfaces; -1: none
    struct { Surface surface; enum { NotGiven, IsFree, IsDrawnIn, IsFinished } state; uint32_t number; } given[F3_GIVEN];      // number: which picture it has
    int isTakingBack;
    void (*tell)(void *context);
    void *context;
    List lists[LISTS], *own;        // own: the one that is said now
    F3Target target;
    int isFresh;                    // nothing was drawn into the picture yet
    int layers;                     // of what is sorted now; 0: nothing is
    Arena sorted, late;             // its draws; and what is to be forgotten after them
    uint32_t found[2];              // the depths it finds: textures, as large as
    int foundWidth, foundHeight;
    uint32_t handed, finished;
    F3Report report;
    Facet3D *next;
};

// What all of them share, under the lock.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t changed = PTHREAD_COND_INITIALIZER;
static Work *firstWork, **lastWork = &firstWork;
static int hasThread, hasGpu;
enum ThingKind { NoThing, BufferThing, TextureThing, ProgramThing, StateThing };
static struct { void *thing; Facet3D *owner; uint8_t kind; } *things;       // by their names, which are Facet's
static uint32_t thingRoom, thingCount = 1, *spare, spareCount;

// MARK: - Names

static uint32_t takeName(Facet3D *owner, enum ThingKind kind, void *thing) { // 0: there is no memory
    pthread_mutex_lock(&lock);
    if (!spareCount && thingCount == thingRoom + !thingRoom) {
        uint32_t room = thingRoom ? thingRoom * 2 : 256;
        void *grown = realloc(things, room * sizeof *things), *names = grown ? realloc(spare, room * sizeof *spare) : NULL;
        if (grown) things = grown;
        if (names) { spare = names; thingRoom = room; }
    }
    uint32_t name = spareCount ? spare[--spareCount] : thingCount < thingRoom ? thingCount++ : 0;
    if (name) { things[name].thing = thing; things[name].owner = owner; things[name].kind = (uint8_t)kind; }
    pthread_mutex_unlock(&lock);
    return name;
}
static void *thingOf(const Facet3D *owner, uint32_t name, enum ThingKind kind) {
    pthread_mutex_lock(&lock);
    void *found = name && name < thingCount && things[name].kind == kind && things[name].owner == owner ? things[name].thing : NULL;
    pthread_mutex_unlock(&lock);
    return found;
}
static void freeProgram(Program *program) {
    for (int side = 0; side < 2; side++) { if (program->shaders[side]) freeShader(program->shaders[side]); free(program->moves[side]); free(program->uniforms[side]); free(program->same[side]); free(program->memory[side]); }
    free(program->sources); free(program->isFlat); free(program);
}
static void freeName(uint32_t name) { // by the thread, when Facet has forgotten it: nobody draws with it any more
    pthread_mutex_lock(&lock);
    void *thing = things[name].thing;
    int kind = things[name].kind;
    things[name].thing = NULL; things[name].kind = NoThing; things[name].owner = NULL;
    spare[spareCount++] = name;
    pthread_mutex_unlock(&lock);
    if (kind == ProgramThing) freeProgram(thing); else if (kind == StateThing || kind == TextureThing) free(thing);
}

// MARK: - The thread

static void *runWork(void *nothing) {
    x51KeepTime(1);         // every picture waits for this
    for (;;) {
        pthread_mutex_lock(&lock);
        while (!firstWork) pthread_cond_wait(&changed, &lock);
        Work *work = firstWork;
        firstWork = work->next;
        if (!firstWork) lastWork = &firstWork;
        pthread_mutex_unlock(&lock);
        work->run(work);
        pthread_mutex_lock(&lock);
        work->isDone = 1;
        pthread_cond_broadcast(&changed);
        pthread_mutex_unlock(&lock);
    }
    return nothing;
}
static void addWork(Work *work) { // under the lock
    work->next = NULL;
    work->isDone = 0;
    *lastWork = work;
    lastWork = &work->next;
    pthread_cond_broadcast(&changed);
}
static void doNow(Work *work, void (*run)(Work *work)) { // after all that was handed over before
    work->run = run;
    pthread_mutex_lock(&lock);
    addWork(work);
    while (!work->isDone) pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
}

// MARK: - To Facet, by the thread

static struct { uint32_t commands, bytes; } card = { 0, COMMAND_ROOM };
static struct { const List *list; Program *program; uint32_t blocks[ALL_BLOCKS], uniforms[2], same[2]; } prepared;      // whose numbers are in the memory now; program NULL: nobody's
static int hasFailed;

static int flushCard(void) { // 0: something of it was not done
    if (!card.commands) return 1;
    int isDone = cardHost->run(card.bytes, card.commands);
    card.commands = 0;
    card.bytes = COMMAND_ROOM;
    prepared.program = NULL;
    if (!isDone) hasFailed = 1;
    return isDone;
}
static int makeRoom(size_t commandBytes, size_t byteCount) {
    if (byteCount > cardHost->size - COMMAND_ROOM) return 0;
    if (card.commands + commandBytes > COMMAND_ROOM || card.bytes + byteCount > cardHost->size) flushCard();
    return 1;
}
static uint32_t take(size_t byteCount, uint32_t step) {
    uint32_t place = (card.bytes + step - 1) / step * step;
    card.bytes = place + (uint32_t)byteCount;
    return place;
}
static void addToCard(const void *command, size_t size) { memcpy(cardHost->memory + card.commands, command, size); card.commands += (uint32_t)size; }
#define HEAD(type, kind) .command = (kind), .wordCount = sizeof(type) / 4

static void putStream(const List *list) {
    size_t most = (cardHost->size - COMMAND_ROOM) / 2;
    for (size_t offset = 0; offset < list->stream.length;) {
        size_t count = list->stream.length - offset < most ? list->stream.length - offset : most;
        FacetBufferCommand command = { HEAD(FacetBufferCommand, FacetPutBuffer), .name = list->streamName, .size = (uint32_t)list->stream.length, .offset = (uint32_t)offset, .byteCount = (uint32_t)count };
        makeRoom(sizeof command, count + 16);
        command.place = take(count, 16);
        memcpy(cardHost->memory + command.place, list->stream.bytes + offset, count);
        addToCard(&command, sizeof command);
        offset += count;
    }
}

static void drawEntry(const List *list, DrawEntry *entry) {
    Program *program = entry->state->program;
    size_t bytes = 2048;
    for (int side = 0; side < 2; side++) bytes += (size_t)(program->shaders[side]->uniformWords + program->shaders[side]->sameCount + 2) * 4;
    if (!makeRoom(sizeof entry->command, bytes)) { hasFailed = 1; return; }
    if (prepared.program != program || prepared.list != list || memcmp(prepared.blocks, entry->blocks, sizeof prepared.blocks)) {
        for (int side = 0; side < 2; side++) {
            const Shader *shader = program->shaders[side];
            Word *uniforms = program->uniforms[side];
            for (int index = 0; index < program->moveCounts[side]; index++) {
                const WordMove *move = &program->moves[side][index];
                memcpy(&uniforms[move->to], list->blocks.bytes + entry->blocks[move->block] + move->from * 4u, 4);
            }
            prepareShader(shader, uniforms, program->same[side], (Word (*)[LANES])(void *)(((uintptr_t)program->memory[side] + 63) & ~(uintptr_t)63));
            prepared.uniforms[side] = take((size_t)(shader->uniformWords + 1) * 4, 256);
            memcpy(cardHost->memory + prepared.uniforms[side], uniforms, (size_t)(shader->uniformWords + 1) * 4);
            prepared.same[side] = take((size_t)(shader->sameCount + 1) * 4, 256);
            memcpy(cardHost->memory + prepared.same[side], program->same[side], (size_t)(shader->sameCount + 1) * 4);
        }
        prepared.program = program;
        prepared.list = list;
        memcpy(prepared.blocks, entry->blocks, sizeof prepared.blocks);
    }
    memcpy(entry->command.uniforms, prepared.uniforms, sizeof prepared.uniforms);
    memcpy(entry->command.same, prepared.same, sizeof prepared.same);
    addToCard(&entry->command, sizeof entry->command);
}

static uint64_t microseconds(void) { struct X51Clock clock; x51ReadUptime(&clock); return (uint64_t)clock.uptimeSeconds * 1000000 + clock.uptimeMicroseconds; }

// Where the picture of now goes: one of those that were given, or -1. Under the lock.
static int chooseGiven(const Facet3D *space) {
    int best = -1;
    for (int index = 0; index < F3_GIVEN && !space->isTakingBack; index++) {
        const Surface *surface = &space->given[index].surface;
        if ((space->given[index].state != IsFree && space->given[index].state != IsFinished) || surface->scale != space->scale || surface->width * surface->scale < space->width || surface->height * surface->scale < space->height) continue;
        if (space->given[index].state == IsFree) return index;
        if (best < 0 || (int32_t)(space->given[index].number - space->given[best].number) < 0) best = index;
    }
    return best;
}

static void drawList(Work *work) {
    List *list = (List *)(void *)work;
    Facet3D *space = list->space;
    uint64_t start = microseconds();
    putStream(list);
    prepared.program = NULL;
    hasFailed = 0;
    for (size_t at = 0; at < list->entries.length;) {
        const Head *head = (const Head *)(const void *)(list->entries.bytes + at);
        uint8_t *body = list->entries.bytes + at + sizeof *head;
        if (head->kind == SaysDraw) drawEntry(list, (DrawEntry *)(void *)body);
        else {
            if (makeRoom(head->commandBytes, head->payloadBytes + 16)) {
                if (head->payloadBytes) {
                    uint32_t place = take(head->payloadBytes, 16);
                    memcpy(cardHost->memory + place, body + (head->commandBytes + 7) / 8 * 8, head->payloadBytes);
                    memcpy(body + head->commandBytes - 4, &place, 4);
                }
                addToCard(body, head->commandBytes);
            } else hasFailed = 1;
            if (head->kind == SaysForget) { flushCard(); freeName(((const FacetForgetCommand *)(const void *)body)->name); }
        }
        at += head->size;
    }
    int aim = -1, given = -1;
    if (list->endsPicture) {
        pthread_mutex_lock(&lock);
        given = chooseGiven(space);
        if (given >= 0) space->given[given].state = IsDrawnIn;
        for (aim = 0; aim == space->shown || aim == space->newest; aim++) {}
        pthread_mutex_unlock(&lock);
        const Surface *surface = given >= 0 ? &space->given[given].surface : &space->surfaces[aim];
        uint32_t width = (uint32_t)space->width, height = (uint32_t)space->height;
        FacetCanvasCommand command = { HEAD(FacetCanvasCommand, FacetShowCanvas), .name = space->color, .isWeakened = 1, .shownWidth = width, .shownHeight = height, .clip = { 0, 0, (int32_t)width, (int32_t)height },
            .width = width, .height = height, .rowPixels = surface->bytesPerRow / 4, .isAim = 1, .isLast = !(space->options & F3Kept),
            .place = (uint32_t)((surface->height - (int)height / space->scale) / 2 * space->scale) * surface->bytesPerRow + (uint32_t)((surface->width - (int)width / space->scale) / 2 * space->scale) * 4 };
        makeRoom(sizeof command, 0);
        addToCard(&command, sizeof command);
        facet.aim = surface->memory;
        facet.aimBytes = (size_t)surface->bytesPerRow * (size_t)(surface->height * surface->scale);
        facetAim = surface->share;
    }
    flushCard();
    facet.aim = NULL;
    list->entries.length = list->blocks.length = list->stream.length = 0;
    pthread_mutex_lock(&lock);
    if (given >= 0) { space->given[given].state = IsFinished; space->given[given].number = space->finished; pthread_cond_broadcast(&changed); } else if (aim >= 0) space->newest = aim;
    if (aim >= 0) { space->finished++; space->report.pictures++; }
    void (*tell)(void *context) = aim >= 0 ? space->tell : NULL;
    void *context = space->context;
    space->report.draws += list->draws;
    space->report.merged += list->merged;
    space->report.failed += (uint32_t)hasFailed + list->refused;
    space->report.drawingMicroseconds += microseconds() - start;
    list->draws = list->merged = list->refused = 0;
    pthread_mutex_unlock(&lock);
    if (tell) tell(context);
}

// MARK: - Saying

static void *grow(Arena *arena, size_t byteCount) { // NULL: there is no memory
    if (arena->length + byteCount > arena->room) {
        size_t room = arena->room ? arena->room * 2 : 65536;
        while (room < arena->length + byteCount) room *= 2;
        uint8_t *grown = realloc(arena->bytes, room);
        if (!grown) return NULL;
        arena->bytes = grown;
        arena->room = room;
    }
    void *place = arena->bytes + arena->length;
    arena->length += byteCount;
    return place;
}

static void *say(Facet3D *space, uint32_t kind, const void *body, size_t bodyBytes, const void *payload, size_t payloadBytes) { // where the body is, or NULL
    Arena *entries = kind == SaysForget && space->layers ? &space->late : &space->own->entries;
    size_t start = entries->length, own = (bodyBytes + 7) / 8 * 8, size = sizeof(Head) + own + (payloadBytes + 7) / 8 * 8;
    uint8_t *to = grow(entries, size);
    if (!to) return NULL;
    *(Head *)(void *)to = (Head){ kind, (uint32_t)size, (uint32_t)bodyBytes, (uint32_t)payloadBytes };
    memcpy(to + sizeof(Head), body, bodyBytes);
    if (payloadBytes) memcpy(to + sizeof(Head) + own, payload, payloadBytes);
    if (entries != &space->late) space->own->last = kind == SaysDraw ? start : (size_t)-1;
    return to + sizeof(Head);
}
#define SAY(space, command) say(space, SaysCommand, &(command), sizeof (command), NULL, 0)

static void sayTarget(Facet3D *space, unsigned clears) {
    const F3Target *target = &space->target;
    FacetTargetsCommand command = { HEAD(FacetTargetsCommand, FacetSetTargets) };
    int isOwn = !target->color && !target->depthTexture, width = space->width, height = space->height, hasStencil = isOwn && space->options & F3Stencil;
    FacetTarget color = { space->color, 0, 0 }, depth = { space->depth, 0, 0 };
    if (!isOwn) {
        const Texture *one = thingOf(space, target->color, TextureThing), *other = thingOf(space, target->depthTexture, TextureThing), *any = one ? one : other;
        if (!any) return;
        color = (FacetTarget){ one ? one->name : 0, (uint32_t)target->layer, (uint32_t)target->level };
        depth = (FacetTarget){ other ? other->name : 0, one ? 0 : (uint32_t)target->layer, one ? 0 : (uint32_t)target->level };
        width = any->description.width >> target->level; height = any->description.height >> target->level;
        if (width < 1) width = 1;
        if (height < 1) height = 1;
        hasStencil = other && other->description.format == F3DepthStencil;
    }
    command.colors[0] = color;
    command.depth = depth;
    if (hasStencil) command.stencil = depth;
    if (target->viewport[2] > 0 && target->viewport[3] > 0) memcpy(command.viewport, target->viewport, sizeof command.viewport); else { command.viewport[2] = width; command.viewport[3] = height; }
    SAY(space, command);
    FacetClearCommand clear = { HEAD(FacetClearCommand, FacetClear), .target = color, .what = 1, .area = { 0, 0, (uint32_t)width, (uint32_t)height }, .mask = 15, .depth = target->depth, .stencil = (uint32_t)target->stencil & 255, .stencilMask = 255 };
    memcpy(clear.color, target->clearColor, sizeof clear.color);
    if (clears & F3ClearColor && color.name) SAY(space, clear);
    clear.target = depth;
    clear.what = 2;
    if (clears & F3ClearDepth && depth.name) SAY(space, clear);
    clear.what = 4;
    if (clears & F3ClearStencil && hasStencil) SAY(space, clear);
}

static void beginList(Facet3D *space) { // when there is one that nobody has any more
    pthread_mutex_lock(&lock);
    for (space->own = NULL; !space->own;) {
        for (int index = 0; index < LISTS; index++) if (space->lists[index].work.isDone) space->own = &space->lists[index];
        if (!space->own) pthread_cond_wait(&changed, &lock);
    }
    space->own->work.isDone = 0;
    pthread_mutex_unlock(&lock);
    space->own->last = (size_t)-1;
    for (int block = 0; block < F3_BLOCKS; block++) space->own->lastBlocks[block] = NONE;
}
static void giveList(Facet3D *space, int endsPicture) {
    List *list = space->own;
    list->endsPicture = endsPicture;
    list->work.run = drawList;
    pthread_mutex_lock(&lock);
    space->handed += (uint32_t)endsPicture;
    addWork(&list->work);
    pthread_mutex_unlock(&lock);
    beginList(space);
}

// A picture begins empty, unless it is said otherwise or what was there is to stay.
static void beginPicture(Facet3D *space) {
    if (!space->isFresh || space->target.color || space->target.depthTexture) return;
    space->isFresh = 0;
    unsigned missing = space->options & F3Kept ? 0 : ~space->target.clears & (F3ClearColor | F3ClearDepth | F3ClearStencil);
    if (!missing) return;
    F3Target said = space->target;
    if (missing & F3ClearColor) { memset(space->target.clearColor, 0, sizeof said.clearColor); space->target.clearColor[3] = 1; }
    if (missing & F3ClearDepth) space->target.depth = 1;
    if (missing & F3ClearStencil) space->target.stencil = 0;
    sayTarget(space, missing);
    space->target = said;
}

void f3Target(Facet3D *space, const F3Target *target) {
    f3Sort(space, 0);
    space->target = *target;
    beginPicture(space);
    sayTarget(space, target->clears);
}

void f3HandOver(Facet3D *space) {
    f3Sort(space, 0);
    beginPicture(space);
    giveList(space, 1);
    space->isFresh = 1;
    space->target = (F3Target){ 0 };
    sayTarget(space, 0);
}

const Surface *f3Show(Facet3D *space, int waits) {
    finishDrawing();                // something may still be drawn with the one before
    pthread_mutex_lock(&lock);
    while (waits && space->finished != space->handed) pthread_cond_wait(&changed, &lock);
    if (space->newest >= 0) { space->shown = space->newest; space->newest = -1; }
    const Surface *surface = space->shown >= 0 ? &space->surfaces[space->shown] : NULL;
    pthread_mutex_unlock(&lock);
    return surface;
}

void f3Tell(Facet3D *space, void (*finished)(void *context), void *context) {
    pthread_mutex_lock(&lock);
    space->tell = finished;
    space->context = context;
    pthread_mutex_unlock(&lock);
}

int f3Give(Facet3D *space, const Surface *surface) {
    int index = 0;
    pthread_mutex_lock(&lock);
    while (index < F3_GIVEN && space->given[index].state != NotGiven) index++;
    if (index < F3_GIVEN) { space->given[index].surface = *surface; space->given[index].state = IsFree; }
    pthread_mutex_unlock(&lock);
    return index < F3_GIVEN;
}
int f3Take(Facet3D *space, Surface *surface) {
    int best = -1;
    pthread_mutex_lock(&lock);
    for (int index = 0; index < F3_GIVEN; index++) if (space->given[index].state == IsFinished && (best < 0 || (int32_t)(space->given[index].number - space->given[best].number) < 0)) best = index;
    if (best >= 0) { *surface = space->given[best].surface; space->given[best].state = NotGiven; }
    pthread_mutex_unlock(&lock);
    return best >= 0;
}
int f3TakeBack(Facet3D *space, Surface surfaces[F3_GIVEN]) {
    int count = 0;
    pthread_mutex_lock(&lock);
    space->isTakingBack = 1;
    for (int index = 0; index < F3_GIVEN; index++) {
        while (space->given[index].state == IsDrawnIn) pthread_cond_wait(&changed, &lock);
        if (space->given[index].state != NotGiven) surfaces[count++] = space->given[index].surface;
        space->given[index].state = NotGiven;
    }
    space->isTakingBack = 0;
    space->shown = space->newest = -1;
    pthread_mutex_unlock(&lock);
    return count;
}

F3Report f3Report(Facet3D *space) {
    pthread_mutex_lock(&lock);
    F3Report report = space->report;
    pthread_mutex_unlock(&lock);
    return report;
}

// MARK: - The picture

static void openCard(Work *work) { useFacet(); hasGpu = cardHost && cardHost->open(); }

// The picture's own color and depth, in place of those before.
static void makeOwnTextures(Facet3D *space) {
    for (int isDepth = 0; isDepth < 2; isDepth++) {
        FacetForgetCommand old = { HEAD(FacetForgetCommand, FacetForgetTexture), .name = isDepth ? space->depth : space->color };
        if (old.name) SAY(space, old);
        FacetTextureCommand command = { HEAD(FacetTextureCommand, FacetMakeTexture), .name = isDepth ? space->depth : space->color, .shape = FacetFlat, .format = !isDepth ? FacetBytes : space->options & F3Stencil ? FacetDepthStencil : FacetDepth,
            .width = (uint32_t)space->width, .height = (uint32_t)space->height, .depth = 1, .levels = 1, .samples = space->options & F3Smooth ? 4 : 1 };
        SAY(space, command);
    }
    space->isFresh = 1;
    space->target = (F3Target){ 0 };
    sayTarget(space, 0);
}

static int makePicture(Facet3D *space, int width, int height, int scale) {
    Surface surfaces[SURFACES];
    int isRight = width > 0 && height > 0 && scale > 0 && width * scale <= 8192 && height * scale <= 8192;        // a Raspberry Pi has 4096, and no larger screen
    for (int index = 0; index < SURFACES; index++) {
        surfaces[index] = isRight ? (Surface){ 0, (uint32_t)(width * scale) * 4, width, height, scale, NULL, NULL } : (Surface){ 0 };
        if (isRight) surfaces[index].memory = x51CreateShare(surfaces[index].bytesPerRow * (uint32_t)(height * scale), X51ShareVideo, &surfaces[index].share);
    }
    for (int index = 0; index < SURFACES; index++) isRight = isRight && surfaces[index].memory;
    if (!isRight) { for (int index = 0; index < SURFACES; index++) if (surfaces[index].memory) x51UnmapShare(surfaces[index].memory); return 0; }
    for (int index = 0; index < SURFACES; index++) { if (space->surfaces[index].memory) x51UnmapShare(space->surfaces[index].memory); space->surfaces[index] = surfaces[index]; }
    space->width = width * scale; space->height = height * scale; space->scale = scale;
    space->shown = space->newest = -1;
    makeOwnTextures(space);
    return 1;
}

void f3SetSmooth(Facet3D *space, int isSmooth) {
    if (!isSmooth == !(space->options & F3Smooth)) return;
    f3Sort(space, 0);
    space->options ^= F3Smooth;
    makeOwnTextures(space);
}

static void waitForAll(Facet3D *space) {
    pthread_mutex_lock(&lock);
    for (int index = 0; index < LISTS; index++) while (&space->lists[index] != space->own && !space->lists[index].work.isDone) pthread_cond_wait(&changed, &lock);
    pthread_mutex_unlock(&lock);
}

Facet3D *f3Open(int width, int height, int scale, unsigned options) {
    pthread_mutex_lock(&lock);
    if (!hasThread) {
        static Work opening;
        pthread_t thread;
        pthread_attr_t attributes;
        pthread_attr_init(&attributes);
        pthread_attr_setstacksize(&attributes, 4 << 20);
        opening.run = openCard;
        if (pthread_create(&thread, &attributes, runWork, NULL) == 0) {
            hasThread = 1;
            pthread_detach(thread);
            addWork(&opening);
            while (!opening.isDone) pthread_cond_wait(&changed, &lock);
        }
        pthread_attr_destroy(&attributes);
    }
    int isThere = hasThread && hasGpu;
    pthread_mutex_unlock(&lock);
    Facet3D *space = isThere ? calloc(1, sizeof *space) : NULL;
    if (!space) return NULL;
    space->options = options;
    int isRight = (space->color = takeName(space, NoThing, NULL)) && (space->depth = takeName(space, NoThing, NULL));
    for (int index = 0; index < LISTS; index++) { space->lists[index].space = space; space->lists[index].work.isDone = 1; isRight = isRight && (space->lists[index].streamName = takeName(space, NoThing, NULL)); }
    beginList(space);
    if (!isRight || !makePicture(space, width, height, scale)) { f3Close(space); return NULL; }
    return space;
}

int f3Resize(Facet3D *space, int width, int height, int scale) {
    if (width * scale == space->width && height * scale == space->height && scale == space->scale) return 1;
    finishDrawing();
    f3Sort(space, 0);
    giveList(space, 0);
    waitForAll(space);
    return makePicture(space, width, height, scale);
}

static void forget(Facet3D *space, uint32_t name, uint32_t kind) {
    FacetForgetCommand command = { HEAD(FacetForgetCommand, kind), .name = name };
    pthread_mutex_lock(&lock);
    if (name) things[name].owner = NULL;        // nobody can use it or forget it once more
    pthread_mutex_unlock(&lock);
    if (name) say(space, SaysForget, &command, sizeof command, NULL, 0);
}

void f3Close(Facet3D *space) {
    if (!space) return;
    static const uint32_t kinds[] = { [BufferThing] = FacetForgetBuffer, [TextureThing] = FacetForgetTexture, [ProgramThing] = FacetForgetProgram, [StateThing] = FacetForgetState };
    finishDrawing();
    f3Sort(space, 0);
    for (int kind = StateThing; kind > NoThing; kind--) for (uint32_t name = 1; name < thingCount; name++) { // states before their programs
        pthread_mutex_lock(&lock);
        int isOwn = things[name].owner == space && things[name].kind == kind;
        pthread_mutex_unlock(&lock);
        if (isOwn) forget(space, name, kinds[kind]);
    }
    forget(space, space->color, FacetForgetTexture);
    forget(space, space->depth, FacetForgetTexture);
    for (int index = 0; index < 2; index++) forget(space, space->found[index], FacetForgetTexture);
    for (int index = 0; index < LISTS; index++) forget(space, space->lists[index].streamName, FacetForgetBuffer);
    giveList(space, 0);
    waitForAll(space);
    for (int index = 0; index < SURFACES; index++) if (space->surfaces[index].memory) x51UnmapShare(space->surfaces[index].memory);
    for (int index = 0; index < F3_GIVEN; index++) if (space->given[index].state != NotGiven) x51UnmapShare(space->given[index].surface.memory);
    for (int index = 0; index < LISTS; index++) { free(space->lists[index].entries.bytes); free(space->lists[index].blocks.bytes); free(space->lists[index].stream.bytes); }
    free(space->sorted.bytes); free(space->late.bytes);
    free(space);
}

// MARK: - Buffers and textures

#define LONGEST_PART (1u << 20)     // of what is said at once

void f3ChangeBuffer(Facet3D *space, F3Buffer buffer, const void *bytes, uint32_t byteCount) {
    if (!thingOf(space, buffer, BufferThing)) return;
    for (uint32_t offset = 0; offset < byteCount; offset += LONGEST_PART) {
        uint32_t count = byteCount - offset < LONGEST_PART ? byteCount - offset : LONGEST_PART;
        FacetBufferCommand command = { HEAD(FacetBufferCommand, FacetPutBuffer), .name = buffer, .size = byteCount, .offset = offset, .byteCount = count };
        say(space, SaysCommand, &command, sizeof command, (const uint8_t *)bytes + offset, count);
    }
}
F3Buffer f3MakeBuffer(Facet3D *space, const void *bytes, uint32_t byteCount) {
    static char isThere;
    F3Buffer made = byteCount ? takeName(space, BufferThing, &isThere) : 0;
    if (made) f3ChangeBuffer(space, made, bytes, byteCount);
    return made;
}
void f3ForgetBuffer(Facet3D *space, F3Buffer buffer) { if (thingOf(space, buffer, BufferThing)) forget(space, buffer, FacetForgetBuffer); }

static size_t texelBytes(enum F3Format format) { return format == F3Floats ? 16 : 4; }

F3Texture f3MakeTexture(Facet3D *space, const F3TextureDescription *description) {
    Texture *made = malloc(sizeof *made);
    if (!made) return 0;
    made->description = *description;
    F3TextureDescription *own = &made->description;
    if (own->layers < 1) own->layers = own->shape == F3Cube ? 6 : 1;
    if (own->levels < 1) own->levels = 1;
    int isRight = own->width > 0 && own->height > 0 && own->width <= 4096 && own->height <= 4096 && (own->shape != F3Flat || own->layers == 1) && (own->shape != F3Cube || own->width == own->height) && own->levels < 14
        && 1 << (own->levels - 1) <= (own->width > own->height ? own->width : own->height) && (own->format == F3Bytes || own->format == F3CurvedBytes || own->format == F3Floats || own->format == F3Depth || own->format == F3DepthStencil);
    made->name = isRight ? takeName(space, TextureThing, made) : 0;
    if (!made->name) { free(made); return 0; }
    FacetTextureCommand command = { HEAD(FacetTextureCommand, FacetMakeTexture), .name = made->name, .shape = (uint32_t)own->shape, .format = (uint32_t)own->format, .width = (uint32_t)own->width, .height = (uint32_t)own->height,
        .depth = own->shape == F3Layers ? (uint32_t)own->layers : 1, .levels = (uint32_t)own->levels, .samples = 1 };
    SAY(space, command);
    return made->name;
}
void f3ForgetTexture(Facet3D *space, F3Texture texture) { if (thingOf(space, texture, TextureThing)) forget(space, texture, FacetForgetTexture); }

static int sizeAt(int size, int level) { return size >> level ? size >> level : 1; }
static int isLevel(const Texture *texture, int level, int layer) { return texture && level >= 0 && level < texture->description.levels && layer >= 0 && layer < texture->description.layers && texture->description.format != F3DepthStencil; }

void f3PutTexels(Facet3D *space, F3Texture texture, int level, int layer, int firstRow, int rowCount, const void *texels) {
    const Texture *own = thingOf(space, texture, TextureThing);
    if (!isLevel(own, level, layer) || firstRow < 0 || rowCount < 1 || firstRow + rowCount > sizeAt(own->description.height, level)) return;
    size_t row = (size_t)sizeAt(own->description.width, level) * texelBytes(own->description.format);
    int most = (int)(LONGEST_PART / row);
    for (int done = 0; done < rowCount; done += most) {
        int count = rowCount - done < most ? rowCount - done : most;
        FacetTexelsCommand command = { HEAD(FacetTexelsCommand, FacetPutTexels), .name = texture, .slice = (uint32_t)layer, .level = (uint32_t)level, .firstRow = (uint32_t)(firstRow + done), .rowCount = (uint32_t)count };
        say(space, SaysCommand, &command, sizeof command, (const uint8_t *)texels + (size_t)done * row, (size_t)count * row);
    }
}

typedef struct { Work work; const Texture *texture; int level, layer, isDone; uint8_t *to; } Taking;
static void takeNow(Work *work) {
    Taking *taking = (Taking *)(void *)work;
    const F3TextureDescription *own = &taking->texture->description;
    size_t row = (size_t)sizeAt(own->width, taking->level) * texelBytes(own->format);
    int height = sizeAt(own->height, taking->level), most = (int)((cardHost->size - COMMAND_ROOM - 64) / row);
    taking->isDone = 1;
    for (int first = 0; first < height && taking->isDone; first += most) {
        int count = height - first < most ? height - first : most;
        FacetTexelsCommand command = { HEAD(FacetTexelsCommand, FacetTakeTexels), .name = taking->texture->name, .slice = (uint32_t)taking->layer, .level = (uint32_t)taking->level, .firstRow = (uint32_t)first, .rowCount = (uint32_t)count };
        makeRoom(sizeof command, (size_t)count * row + 16);
        command.place = take((size_t)count * row, 16);
        addToCard(&command, sizeof command);
        uint32_t place = command.place;
        taking->isDone = flushCard();
        if (taking->isDone) memcpy(taking->to + (size_t)first * row, cardHost->memory + place, (size_t)count * row);
    }
}
int f3TakeTexels(Facet3D *space, F3Texture texture, int level, int layer, void *texels) {
    Taking taking = { .texture = thingOf(space, texture, TextureThing), .level = level, .layer = layer, .to = texels };
    if (!isLevel(taking.texture, level, layer)) return 0;
    f3Sort(space, 0);
    giveList(space, 0);
    sayTarget(space, 0);
    doNow(&taking.work, takeNow);
    return taking.isDone;
}

// MARK: - Programs

typedef struct { Work work; Facet3D *space; const F3ProgramDescription *description; char *problem; size_t room; Program *made; } Making;

static int refuse(Making *making, const char *why, const char *what) { if (making->problem && making->room) snprintf(making->problem, making->room, "%s%s", why, what); return 0; }

static int placeOfName(const char *const *names, int count, const char *name) {
    for (int index = 0; index < count; index++) if (names[index] && strcmp(names[index], name) == 0) return index;
    return -1;
}

static int linkProgram(Making *making) {
    Program *made = making->made;
    const F3ProgramDescription *description = making->description;
    for (int side = 0; side < 2; side++) {
        made->shaders[side] = readShader(side ? description->pixels : description->corners, side ? PixelShader : CornerShader, 1);
        if (!made->shaders[side]) return refuse(making, "There is not enough memory", "");
        if (made->shaders[side]->problem) return refuse(making, side ? "Pixels: " : "Corners: ", made->shaders[side]->problem);
    }
    const Shader *corner = made->shaders[0], *pixel = made->shaders[1];
    made->sources = malloc((size_t)(pixel->inputWords + 1) * sizeof(int));
    made->isFlat = calloc((size_t)pixel->inputWords + 1, 1);
    if (!made->sources || !made->isFlat) return refuse(making, "There is not enough memory", "");
    for (int index = 0; index < pixel->inputWords; index++) made->sources[index] = -1;
    for (const ShaderField *field = pixel->inputs; field; field = field->next) {
        const ShaderField *from = corner->outputs;
        while (from && strcmp(from->name, field->name) != 0) from = from->next;
        if (!from && field->isUsed) return refuse(making, "The corners do not give ", field->name);
        if (from && (from->kind != field->kind || from->rows != field->rows || from->columns != field->columns || from->count != field->count)) return refuse(making, "The corners give something else as ", field->name);
        for (int index = 0; index < field->rows * field->columns * field->count; index++) { made->sources[field->slot + index] = from ? from->slot + index : -1; made->isFlat[field->slot + index] = field->isFlat || field->kind != KindFloat; }
    }
    for (int side = 0; side < 2; side++) {
        const Shader *shader = made->shaders[side];
        made->uniforms[side] = calloc((size_t)shader->uniformWords + 1, sizeof(Word));
        made->same[side] = calloc((size_t)shader->sameCount + 1, sizeof(Word));
        made->memory[side] = calloc(1, (size_t)shader->registerCount * sizeof(Word[LANES]) + 64);
        made->moves[side] = malloc((size_t)(shader->uniformWords + 1) * sizeof(WordMove));
        if (!made->uniforms[side] || !made->same[side] || !made->memory[side] || !made->moves[side]) return refuse(making, "There is not enough memory", "");
        for (const ShaderField *field = shader->uniforms; field; field = field->next) {
            if (!field->isUsed || field->kind == KindSampler) continue;
            if (field->block < 0) return refuse(making, "It is in no block: ", field->name);
            const ShaderBlock *block = shader->blocks;
            for (int number = 0; block && number < field->block; number++) block = block->next;
            int which = block ? strcmp(block->name, "f3Sorting") == 0 ? OWN_BLOCK : placeOfName(description->blocks, F3_BLOCKS, block->name) : -1;
            if (which < 0) return refuse(making, "The description does not name the block ", block ? block->name : "?");
            if ((uint32_t)block->size > made->blockBytes[which]) made->blockBytes[which] = (uint32_t)(block->size + 3) / 4 * 4;
            for (int one = 0, slot = field->slot; one < field->count; one++) for (int column = 0; column < field->columns; column++) for (int row = 0; row < field->rows; row++, slot++) {
                int at = field->offset + one * field->stride + (field->isTurned ? row * 16 + column * 4 : column * 16 + row * 4);
                made->moves[side][made->moveCounts[side]++] = (WordMove){ (uint16_t)slot, (uint16_t)(at / 4), (uint8_t)which };
            }
        }
        for (int index = 0; index < shader->textureCount; index++) {
            const ShaderField *field = shader->uniforms;
            while (field && !(field->kind == KindSampler && shader->textures[index].slot >= field->slot && shader->textures[index].slot < field->slot + field->count)) field = field->next;
            int which = field ? strcmp(field->name, "f3Found") == 0 ? FOUND_TEXTURE : placeOfName(description->textures, F3_TEXTURES, field->name) : -1, unit = unitOf(shader, index);
            if (which < 0) return refuse(making, "The description does not name the texture ", field ? field->name : "?");
            if (unit >= FACET_TEXTURES) return refuse(making, "It looks into too many textures", "");
            made->slots[side][unit] = (uint8_t)(which + 1);
        }
    }
    return 1;
}

static void makeNow(Work *work) {
    Making *making = (Making *)(void *)work;
    Program *made = making->made;
    static FacetProgramCommand command;
    size_t bytes = 8192;
    if (!linkProgram(making)) goto failed;
    memset(&command, 0, sizeof command);
    command.command = FacetMakeProgram; command.wordCount = sizeof command / 4;
    for (int side = 0; side < 2; side++) { const Shader *shader = made->shaders[side]; bytes += (size_t)shader->stepCount * sizeof(Step) + (size_t)(shader->spreadCount * 2 + shader->sameCount + 128) * 4 + (size_t)shader->textureCount * sizeof(FacetLook); }
    flushCard();
    if (!makeRoom(sizeof command, bytes)) { refuse(making, "It is too long", ""); goto failed; }
    for (int side = 0; side < 2; side++) if (!describeShader((const Shader *const *)made->shaders, made->sources, side, cardHost->memory, &card.bytes, &command.shaders[side])) { refuse(making, "The GPU cannot have it: too much goes from corners to pixels, or too many textures", ""); goto failed; }
    memset(command.inputs, -1, sizeof command.inputs);
    const Shader *corner = made->shaders[0], *pixel = made->shaders[1];
    for (const ShaderField *field = corner->inputs; field; field = field->next) if (field->isUsed) {
        if (field->location < 0 || field->location + field->columns > F3_ATTRIBUTES) { refuse(making, "It has no location: ", field->name); goto failed; }
        for (int column = 0; column < field->columns; column++) for (int row = 0; row < field->rows; row++) command.inputs[field->location + column][row] = corner->inputRegisters[field->slot + column * field->rows + row];
    }
    for (int index = 0, link = 0; index < pixel->inputWords; index++) if (pixel->inputRegisters[index] >= 0) { if (made->isFlat[index]) command.flat[link / 32] |= 1u << link % 32; link++; }
    made->name = takeName(making->space, ProgramThing, made);
    if (!made->name) { refuse(making, "There is not enough memory", ""); goto failed; }
    command.name = made->name;
    addToCard(&command, sizeof command);
    if (flushCard()) return;
    refuse(making, "The GPU refuses it", "");
    freeName(made->name);
    making->made = NULL;
    return;
failed:
    card.bytes = card.commands ? card.bytes : COMMAND_ROOM;
    freeProgram(made);
    making->made = NULL;
}

// A pixel is only drawn if it is nearer than what was found there; as near, too, if f3AsNear is more than 0. The depth that a shader sees is
// another one in the last bits than the GPU has, and not always the same: what is less than that apart counts as equal.
static char *sortingPixels(const char *pixels) {
    static const char before[] = "\n#define main f3Main\n#line 2\n", after[] = "\n#undef main\nuniform highp sampler2D f3Found; layout(std140) uniform f3Sorting { highp float f3AsNear; };\n"
        "void main() { f3Main(); if (%s >= texelFetch(f3Found, ivec2(gl_FragCoord.xy), 0).r + (f3AsNear > 0.0 ? 0.00000024 : -0.00000024)) discard; }\n";
    size_t first = strcspn(pixels, "\n"), room = strlen(pixels) + sizeof before + sizeof after + 32;     // its first line says the version
    char *made = malloc(room);
    if (!made) return NULL;
    int length = snprintf(made, room, "%.*s%s%s", (int)first, pixels, before, pixels[first] ? pixels + first + 1 : "");
    snprintf(made + length, room - (size_t)length, after, strstr(pixels, "gl_FragDepth") ? "gl_FragDepth" : "gl_FragCoord.z");
    return made;
}

static Program *makeProgram(Facet3D *space, const F3ProgramDescription *description, char *problem, size_t room) {
    Making making = { .space = space, .description = description, .problem = problem, .room = room, .made = calloc(1, sizeof(Program)) };
    if (!making.made) { refuse(&making, "There is not enough memory", ""); return NULL; }
    doNow(&making.work, makeNow);
    return making.made;
}
F3Program f3MakeProgram(Facet3D *space, const F3ProgramDescription *description, char *problem, size_t room) {
    if (problem && room) problem[0] = 0;
    Program *made = makeProgram(space, description, problem, room);
    if (!made || !description->isSorted) return made ? made->name : 0;
    F3ProgramDescription own = *description;
    char *pixels = sortingPixels(description->pixels);
    own.pixels = pixels;
    if (description->textures[FOUND_TEXTURE] && problem && room) snprintf(problem, room, "One that is sorted has a texture less");
    else if (pixels) made->sorting = makeProgram(space, &own, problem, room);
    free(pixels);
    if (made->sorting) return made->name;
    f3ForgetProgram(space, made->name);
    return 0;
}
void f3ForgetProgram(Facet3D *space, F3Program program) {
    const Program *own = thingOf(space, program, ProgramThing);
    if (!own) return;
    if (own->sorting) forget(space, own->sorting->name, FacetForgetProgram);
    forget(space, program, FacetForgetProgram);
}

// MARK: - States. Facet's numbers for these things are OpenGL's

static const uint32_t testNumbers[] = { 0, 0x200, 0x201, 0x202, 0x203, 0x204, 0x205, 0x206, 0x207 };

static FacetStencil stencilOf(const F3StencilSide *side) {
    static const uint32_t changes[] = { 0x1E00, 0, 0x1E01, 0x1E02, 0x1E03, 0x150A, 0x8507, 0x8508 };
    return (FacetStencil){ side->test ? testNumbers[side->test] : 0x207, side->reference, side->reads, side->writes, changes[side->fails], changes[side->depthFails], changes[side->passes] };
}

static State *makeState(Facet3D *space, const F3StateDescription *description, Program *program) {
    static const uint32_t modes[] = { 4, 5, 6, 1, 3, 0 }, kinds[] = { 0x1406, 0x140B, 0x1400, 0x1401, 0x1402, 0x1403, 0x1404, 0x1405, 0x8D9F, 0x8368 };
    static const uint32_t factors[] = { 0, 1, 0x300, 0x301, 0x302, 0x303, 0x304, 0x305, 0x306, 0x307, 0x308 }, equations[] = { 0x8006, 0x800A, 0x800B, 0x8007, 0x8008 }, wraps[] = { 0x2901, 0x812F, 0x8370 };
    FacetStateCommand *command = calloc(1, sizeof *command);
    State *made = calloc(1, sizeof *made);
    if (!program || !command || !made || description->attributeCount > F3_ATTRIBUTES) goto failed;
    FacetDrawCommand *draw = &command->draw;
    *draw = (FacetDrawCommand){ HEAD(FacetDrawCommand, FacetDraw), .program = program->name, .mode = modes[description->mode], .breaks = 1, .depthRange = { 0, 1 }, .offsetFactor = description->offsetFactor, .offsetUnits = description->offsetUnits,
        .culls = (uint32_t[]){ 0, 0x405, 0x404 }[description->culls], .front = 0x901, .depthFunction = testNumbers[description->depthTest], .writesDepth = description->writesDepth != 0, .colorMask = ~(uint32_t)description->leavesColors & 15,
        .blends = description->blends != 0, .offsets = description->offsetFactor != 0 || description->offsetUnits != 0,
        .blendEquation = { equations[description->color.equation], equations[description->alpha.equation] }, .blendFrom = { factors[description->color.source], factors[description->alpha.source] }, .blendTo = { factors[description->color.aim], factors[description->alpha.aim] },
        .hasStencil = description->hasStencil != 0, .stencils = { stencilOf(&description->front), stencilOf(&description->back) } };
    for (int index = 0; index < F3_ATTRIBUTES; index++) draw->attributes[index].fixed[3] = 1;
    for (int index = 0; index < description->attributeCount; index++) {
        const F3Attribute *own = &description->attributes[index];
        if (own->stream >= F3_STREAMS || own->location >= F3_ATTRIBUTES || own->size < 1 || own->size > 4 || !description->streams[own->stream].stride) goto failed;
        draw->attributes[own->location] = (FacetAttribute){ .buffer = own->stream + 1u, .offset = own->offset, .stride = description->streams[own->stream].stride, .divisor = description->streams[own->stream].isPerCopy != 0, .type = kinds[own->kind], .size = own->size, .isNormal = own->isNormal != 0, .isWhole = own->isWhole != 0, .fixed = { 0, 0, 0, 1 } };
        made->streams |= 1 << own->stream;
        made->strides[own->stream] = description->streams[own->stream].isPerCopy ? 0 : description->streams[own->stream].stride;
    }
    for (int side = 0; side < 2; side++) for (int unit = 0; unit < FACET_TEXTURES; unit++) if (program->slots[side][unit]) {
        const F3Look *look = &description->looks[program->slots[side][unit] - 1];
        uint32_t least = look->levels == F3OneLevel ? look->isSmooth ? 0x2601 : 0x2600 : (look->isSmooth ? 0x2701 : 0x2700) + (look->levels == F3SmoothLevels ? 2 : 0);
        draw->textures[side][unit] = (FacetTexture){ .name = program->slots[side][unit], .minimum = least, .magnified = look->isSmooth ? 0x2601 : 0x2600, .wrap = { wraps[look->across], wraps[look->down], 0x812F },
            .compares = look->compares != F3NoTest, .compareFunction = look->compares ? testNumbers[look->compares] : 0x203, .last = FACET_ALL_LEVELS, .leastLevel = -1000, .mostLevel = 1000 };
    }
    made->program = program;
    made->mode = description->mode;
    made->name = takeName(space, StateThing, made);
    if (!made->name) goto failed;
    command->command = FacetMakeState; command->wordCount = sizeof *command / 4; command->name = made->name;
    say(space, SaysCommand, command, sizeof *command, NULL, 0);
    free(command);
    return made;
failed:
    free(command);
    free(made);
    return NULL;
}
F3State f3MakeState(Facet3D *space, const F3StateDescription *description) {
    Program *program = thingOf(space, description->program, ProgramThing);
    State *made = program ? makeState(space, description, program) : NULL;
    if (!made) return 0;
    if (program->sorting) for (int index = 0; index < SORTING_PARTS; index++) { // the same three times more, for f3Sort
        F3StateDescription part = *description;
        part.hasStencil = 0;
        part.depthTest = index == Finds ? F3GreaterEqual : index == Mixes ? F3Equal : F3NoTest;
        part.writesDepth = index == Finds;
        if (index == Finds) { part.leavesColors = 15; part.blends = 0; }
        made->parts[index] = makeState(space, &part, program->sorting);
        if (!made->parts[index]) { f3ForgetState(space, made->name); return 0; }
    }
    return made->name;
}
void f3ForgetState(Facet3D *space, F3State state) {
    const State *own = thingOf(space, state, StateThing);
    if (!own) return;
    for (int index = 0; index < SORTING_PARTS; index++) if (own->parts[index]) f3ForgetState(space, own->parts[index]->name);
    forget(space, state, FacetForgetState);
}

// MARK: - Drawing

void *f3Stream(Facet3D *space, uint32_t count, uint32_t stride, uint32_t *first) {
    Arena *stream = &space->own->stream;
    if (!stride) return NULL;
    size_t gap = (stride - stream->length % stride) % stride;
    uint8_t *place = grow(stream, gap + (size_t)count * stride);
    if (!place) return NULL;
    *first = (uint32_t)((stream->length - (size_t)count * stride) / stride);
    return place + gap;
}

// All that is sorted, once more, with one of the states each has for it. found: the depths that it is to be nearer than.
static void drawSorted(Facet3D *space, int part, uint32_t found, int isAsNear) {
    List *list = space->own;
    const float own[4] = { (float)isAsNear, 0, 0, 0 };
    uint8_t *block = grow(&list->blocks, sizeof own);
    if (!block) { list->refused++; return; }
    memcpy(block, own, sizeof own);
    for (size_t at = 0; at < space->sorted.length; at += sizeof(DrawEntry)) {
        DrawEntry entry = *(const DrawEntry *)(const void *)(space->sorted.bytes + at);
        entry.state = entry.state->parts[part];
        entry.command.state = entry.state->name;
        entry.blocks[OWN_BLOCK] = (uint32_t)(block - list->blocks.bytes);
        entry.command.textures[FOUND_TEXTURE] = found;
        say(space, SaysDraw, &entry, sizeof entry, NULL, 0);
    }
}

// From the back to the front: the farthest that is there of each pixel and nearer than the one before is found, as a depth, and then what
// is as deep as that is drawn over the picture. In the end what is nearer than all that were found.
static void finishSorting(Facet3D *space) {
    int layers = space->layers;
    FacetTargetsCommand command = { HEAD(FacetTargetsCommand, FacetSetTargets) };
    space->layers = 0;
    const F3Target *target = &space->target;
    const Texture *color = thingOf(space, target->color, TextureThing), *depth = thingOf(space, target->depthTexture, TextureThing);
    int isOwn = !target->color && !target->depthTexture, isRight = isOwn ? !(space->options & F3Smooth) : color && depth && color->description.shape == F3Flat && depth->description.shape == F3Flat && target->level == 0 && target->layer == 0;
    int width = isOwn ? space->width : color ? color->description.width : 0, height = isOwn ? space->height : color ? color->description.height : 0;
    if (space->sorted.length && isRight) {
        for (int index = 0; index < 2; index++) if (!space->found[index]) isRight = isRight && (space->found[index] = takeName(space, NoThing, NULL));
    }
    if (space->sorted.length && !isRight) space->own->refused++;
    if (space->sorted.length && isRight) {
        if (space->foundWidth != width || space->foundHeight != height) for (int index = 0; index < 2; index++) {
            FacetForgetCommand old = { HEAD(FacetForgetCommand, FacetForgetTexture), .name = space->found[index] };
            if (space->foundWidth) SAY(space, old);
            FacetTextureCommand made = { HEAD(FacetTextureCommand, FacetMakeTexture), .name = space->found[index], .shape = FacetFlat, .format = FacetDepth, .width = (uint32_t)width, .height = (uint32_t)height, .depth = 1, .levels = 1, .samples = 1 };
            SAY(space, made);
        }
        space->foundWidth = width; space->foundHeight = height;
        const FacetTarget into = { isOwn ? space->color : color->name, 0, 0 };
        const uint32_t there = isOwn ? space->depth : depth->name;
        if (target->viewport[2] > 0 && target->viewport[3] > 0) memcpy(command.viewport, target->viewport, sizeof command.viewport); else { command.viewport[2] = width; command.viewport[3] = height; }
        for (int layer = 0; layer < layers; layer++) {
            uint32_t found = space->found[layer & 1], before = layer ? space->found[~layer & 1] : there;
            FacetClearCommand clear = { HEAD(FacetClearCommand, FacetClear), .target = { found, 0, 0 }, .what = 2, .area = { 0, 0, (uint32_t)width, (uint32_t)height }, .mask = 15, .depth = 0 };
            command.colors[0] = (FacetTarget){ 0 };
            command.depth = clear.target;
            SAY(space, command);
            SAY(space, clear);
            drawSorted(space, Finds, before, !layer);
            command.colors[0] = into;
            SAY(space, command);
            drawSorted(space, Mixes, before, !layer);
        }
        command.depth = (FacetTarget){ 0 };
        SAY(space, command);
        drawSorted(space, Ends, space->found[(layers - 1) & 1], 0);
        sayTarget(space, 0);
    }
    space->sorted.length = 0;
    if (!space->late.length) return;
    uint8_t *to = grow(&space->own->entries, space->late.length);       // what was to be forgotten meanwhile
    if (to) memcpy(to, space->late.bytes, space->late.length);
    space->own->last = (size_t)-1;
    space->late.length = 0;
}

void f3Draw(Facet3D *space, const F3Draw *draw) {
    State *state = thingOf(space, draw->state, StateThing);
    List *list = space->own;
    if (!state || (space->layers && !state->parts[Finds])) { list->refused++; return; }
    if (!draw->count) return;
    beginPicture(space);
    DrawEntry entry = { .state = state, .command = { HEAD(FacetDrawStateCommand, FacetDrawState), .state = state->name, .count = draw->count, .first = draw->first, .copies = draw->copies ? draw->copies : 1, .elements = draw->indices, .elementOffset = draw->indexOffset, .elementType = !draw->indices ? 0 : draw->hasWideIndices ? 0x1405 : 0x1403 } };
    FacetDrawStateCommand *command = &entry.command;
    for (int index = 0; index < F3_STREAMS; index++) if (state->streams >> index & 1) {
        command->streams[index] = draw->streams[index] == F3StreamBuffer ? list->streamName : draw->streams[index];
        command->offsets[index] = draw->offsets[index];
    }
    if (draw->indices == F3StreamBuffer) command->elements = list->streamName;
    memcpy(command->textures, draw->textures, sizeof command->textures);
    if (draw->area[2] > draw->area[0] && draw->area[3] > draw->area[1]) memcpy(command->area, draw->area, sizeof command->area);
    else command->area[2] = command->area[3] = 1 << 20;
    for (int index = 0; index < F3_BLOCKS; index++) {
        uint32_t bytes = state->program->blockBytes[index], last = list->lastBlocks[index];
        entry.blocks[index] = NONE;
        if (!bytes) continue;
        if (!draw->blocks[index]) { list->refused++; return; }
        if (last == NONE || last + bytes > list->blocks.length || memcmp(list->blocks.bytes + last, draw->blocks[index], bytes)) {
            uint8_t *to = grow(&list->blocks, bytes);
            if (!to) { list->refused++; return; }
            memcpy(to, draw->blocks[index], bytes);
            last = list->lastBlocks[index] = (uint32_t)(to - list->blocks.bytes);
        }
        entry.blocks[index] = last;
    }
    entry.blocks[OWN_BLOCK] = NONE;
    list->draws++;
    DrawEntry *before = space->layers ? space->sorted.length ? (DrawEntry *)(void *)(space->sorted.bytes + space->sorted.length) - 1 : NULL
        : list->last != (size_t)-1 ? (DrawEntry *)(void *)(list->entries.bytes + list->last + sizeof(Head)) : NULL;
    if (before && before->state == state && command->copies == 1 && (state->mode == F3Triangles || state->mode == F3Lines || state->mode == F3Points)) {
        FacetDrawStateCommand *other = &before->command;
        int follows = command->elements ? other->first == command->first && other->elementOffset + other->count * (draw->hasWideIndices ? 4 : 2) == command->elementOffset : other->first + other->count == command->first;
        if (follows && other->copies == 1 && other->elements == command->elements && other->elementType == command->elementType && !memcmp(before->blocks, entry.blocks, sizeof entry.blocks) && !memcmp(other->streams, command->streams, sizeof other->streams)
            && !memcmp(other->offsets, command->offsets, sizeof other->offsets) && !memcmp(other->textures, command->textures, sizeof other->textures) && !memcmp(other->area, command->area, sizeof other->area)) {
            other->count += command->count;
            list->merged++;
            return;
        }
    }
    if (space->layers) { DrawEntry *to = grow(&space->sorted, sizeof entry); if (to) *to = entry; else list->refused++; return; }
    say(space, SaysDraw, &entry, sizeof entry, NULL, 0);
}

// MARK: - Sorting

void f3Sort(Facet3D *space, int layers) {
    if (space->layers) finishSorting(space);
    space->layers = layers < 0 ? 0 : layers > MOST_LAYERS ? MOST_LAYERS : layers;
}
