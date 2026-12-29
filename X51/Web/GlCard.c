// WebGL with the computer's own part for it, Facet, where there is one. What a page has is kept
// here as always, and there too as soon as it is drawn with. Of every picture it is known which of
// the two is newer, so what Facet cannot do is done by GlDraw.c in between, and nobody sees it.
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Paint.h"
#include "Script.h"
#include "Facet.h"

const CardHost *cardHost;           // NULL: there is none

#define COMMAND_ROOM (1u << 20)   // at the start of the memory; the rest is for what belongs to them
static struct { int isOpen, hasFailed; uint32_t names, commands, bytes; } card;

int hasCard(void) {
    if (!cardHost) return 0;
    if (!card.isOpen) { card.isOpen = 1; card.hasFailed = !cardHost->open(); card.bytes = COMMAND_ROOM; }
    return !card.hasFailed;
}

static uint32_t roundedTo(uint32_t value, uint32_t step) { return (value + step - 1) / step * step; }

static int flushCard(void) { // 0: something of it was not done
    if (!card.commands) return 1;
    int isDone = cardHost->run(card.bytes, card.commands);
    card.commands = 0;
    card.bytes = COMMAND_ROOM;
    return isDone;
}

static void sendOn(void) { // the same, where nobody asks how it went
    CardHost *host = (CardHost *)cardHost;
    int was = host->showsLater;
    if (!host->isDirect) host->showsLater = 1;
    flushCard();
    host->showsLater = was;
}

static int makeRoom(size_t commandBytes, size_t byteCount) {
    if (byteCount > cardHost->size - COMMAND_ROOM) return 0;
    if (card.commands + commandBytes > COMMAND_ROOM || card.bytes + byteCount > cardHost->size) sendOn();
    return 1;
}
static uint32_t take(size_t byteCount, uint32_t step) { // room for it was made
    uint32_t place = roundedTo(card.bytes, step);
    card.bytes = place + (uint32_t)byteCount;
    return place;
}
static void addCommand(void *command, uint32_t kind, size_t size) {
    uint32_t head[2] = { kind, (uint32_t)(size / 4) };
    memcpy(command, head, sizeof head);
    memcpy(cardHost->memory + card.commands, command, size);
    card.commands += (uint32_t)size;
}
#define ADD(command, kind) addCommand(&(command), kind, sizeof (command))

void forgetOnCard(uint32_t name, int isBuffer) {
    FacetForgetCommand command = { .name = name };
    if (!name || !hasCard() || !makeRoom(sizeof command, 0)) return;
    ADD(command, isBuffer ? FacetForgetBuffer : FacetForgetTexture);
}
void forgetProgramOnCard(GlProgram *program) {
    FacetForgetCommand command = { .name = program->card };
    if (program->card && hasCard() && makeRoom(sizeof command, 0)) ADD(command, FacetForgetProgram);
    program->card = 0;
    program->isRefused = program->capturing = 0;
}

// Pages ask again and again, and each time it is another count: so that names do not grow for ever, one that was forgotten is given again.
#define SPARE_NAMES 1024
static uint32_t spareNames[SPARE_NAMES];
static int spareCount;

void forgetCountOnCard(GlQuery *query) {
    FacetForgetCommand command = { .name = query->card };
    if (query->card && hasCard() && makeRoom(sizeof command, 0)) ADD(command, FacetForgetCount);
    if (query->card && spareCount < SPARE_NAMES) spareNames[spareCount++] = query->card;
    query->card = 0;
}

#define COUNTS_TOGETHER 1024

// Pages ask for one after the other, and each would be a run of its own: so what is known of others by then is taken with it.
int isPassed(Gl *gl, GlQuery *query) {
    if (query->passed || !query->card) return query->passed != 0;
    GlQuery *asked[COUNTS_TOGETHER] = { query };
    int count = 1;
    for (Thing *thing = gl->things; thing && count < COUNTS_TOGETHER; thing = thing->next) {
        GlQuery *other = (GlQuery *)thing;
        if (thing->kind == ThingQuery && other != gl->query && other != query && other->card) asked[count++] = other;
    }
    size_t bytes = (size_t)count * sizeof(uint32_t);
    int isDone = makeRoom((size_t)count * sizeof(FacetTakeCountCommand), bytes + 16);
    uint32_t place = isDone ? take(bytes, 16) : 0;
    for (int index = 0; isDone && index < count; index++) { FacetTakeCountCommand command = { .name = asked[index]->card, .isAwaited = index == 0, .place = place + (uint32_t)index * 4 }; ADD(command, FacetTakeCount); }
    isDone = isDone && flushCard();
    for (int index = 0; index < count; index++) {
        uint32_t seen = 1;              // if it is not known, better too much is drawn than too little
        if (isDone) memcpy(&seen, cardHost->memory + place + (size_t)index * 4, sizeof seen);
        else if (index) break;
        if (index && seen == 2) continue;
        asked[index]->passed |= seen;
        forgetCountOnCard(asked[index]);
    }
    return query->passed != 0;
}

// MARK: - Pictures

static size_t texelBytes(const Plane *plane) { return plane->store == StoreFloats || plane->store == StoreWholes ? 16 : 4; }
static int needsAllBits(int format) { return format < 0x8000 || format == 0x8814 || format == 0x8815 || format == 0x8230 || format == 0x822E; }      // floats of 32 bits, or not said
static uint32_t formatOf(const Plane *plane) { return plane->store == StoreFloats ? cardHost->isDirect && !needsAllBits(plane->format) ? FacetHalves : FacetFloats : plane->store == StoreWholes ? FacetWholes : plane->store == StoreDepth ? plane->stencil ? FacetDepthStencil : FacetDepth : plane->isCurved ? FacetCurvedBytes : FacetBytes; }

// Moves all of a picture one way or the other, as many rows at a time as there is room for.
static int movePlane(Plane *plane, int isTaken) {
    size_t row = (size_t)plane->width * (size_t)plane->samples, bytes = row * (texelBytes(plane) + (plane->stencil ? 1 : 0)), room = cardHost->size - COMMAND_ROOM - 64;
    int most = bytes ? (int)(room / bytes < 8192 ? room / bytes : 8192) : 0;
    if (!most) return 0;
    for (int layer = 0; layer < plane->depth; layer++) for (int first = 0; first < plane->height;) {
        int count = plane->height - first < most ? plane->height - first : most;
        size_t from = placeIn(plane, 0, first, layer), texels = row * (size_t)count, size = texels * texelBytes(plane);
        FacetTexelsCommand command = { .name = plane->card, .slice = (uint32_t)(plane->slice + layer), .level = (uint32_t)plane->level, .firstRow = (uint32_t)first, .rowCount = (uint32_t)count };
        if (!makeRoom(sizeof command, texels * 17 + 64 > room ? size + (plane->stencil ? texels : 0) + 16 : size + (plane->stencil ? texels : 0) + 16)) return 0;
        command.place = take(size + (plane->stencil ? texels : 0), 16);
        uint8_t *there = cardHost->memory + command.place, *here = (uint8_t *)plane->data + from * texelBytes(plane);
        if (!isTaken) { memcpy(there, here, size); if (plane->stencil) memcpy(there + size, plane->stencil + from, texels); }
        ADD(command, isTaken ? FacetTakeTexels : FacetPutTexels);
        if (isTaken) {
            if (!flushCard()) return 0;
            memcpy(here, there, size);
            if (plane->stencil) memcpy(plane->stencil + from, there + size, texels);
        }
        first += count;
    }
    return 1;
}

#define USES_ALONE 300              // after so many the memory here is worth more than to have it here too
#define BYTES_ALONE (128u << 10)

// Facet has used it once more.
static void countUse(Plane *plane) {
    size_t texels = (size_t)plane->width * (size_t)plane->height * (size_t)plane->depth * (size_t)plane->samples;
    if (plane->isAway || ++plane->uses < USES_ALONE || !cardHost->forget || texels * texelBytes(plane) < BYTES_ALONE) return;
    plane->isAway = plane->isOnCard = 1;
    cardHost->forget(plane->data, texels * texelBytes(plane));
    if (plane->stencil) cardHost->forget(plane->stencil, texels);
}

// Before the picture is read or changed here.
void useHere(Plane *plane, int isChanged) {
    plane->uses = plane->isAway = 0;
    if (plane->isOnCard) { plane->isOnCard = 0; movePlane(plane, 1); }
    if (isChanged) plane->isSent = 0;
}
void useTextureHere(GlTexture *texture, int isChanged) { for (int face = 0; face < 6; face++) for (int level = 0; level < LEVELS; level++) if (texture->levels[face][level].data) useHere(&texture->levels[face][level], isChanged); }

static int send(Plane *plane) {
    if (plane->isSent) return 1;
    plane->isSent = movePlane(plane, 0);
    return plane->isSent;
}

static uint32_t makeOnCard(const Plane *plane, uint32_t shape, int levels, int isWritten) {
    FacetTextureCommand command = { .name = ++card.names, .shape = shape, .format = formatOf(plane), .width = (uint32_t)plane->width, .height = (uint32_t)plane->height, .depth = (uint32_t)plane->depth, .levels = (uint32_t)levels, .isWritten = (uint32_t)isWritten, .samples = (uint32_t)plane->samples };
    if (plane->width < 1 || plane->height < 1 || !makeRoom(sizeof command, 0)) return 0;
    ADD(command, FacetMakeTexture);
    return command.name;
}

// One that is no texture's.
static int placePlane(Plane *plane) {
    if (!plane->card) { plane->card = makeOnCard(plane, FacetFlat, 1, 0); plane->isOwner = plane->card != 0; plane->isSent = 0; }
    return plane->card != 0;
}

// How many levels, from the first, belong together on all sides.
static int levelsOf(const GlTexture *texture) {
    const Plane *first = &texture->levels[0][0];
    int faces = texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1, level = 0, width = first->width, height = first->height, depth = first->depth;
    for (; level < LEVELS; level++) {
        for (int face = 0; face < faces; face++) {
            const Plane *plane = &texture->levels[face][level];
            if (!plane->data || plane->width != width || plane->height != height || plane->depth != depth || plane->store != first->store || plane->isCurved != first->isCurved || plane->samples != 1 || !plane->stencil != !first->stencil) return level;
        }
        if (width == 1 && height == 1 && (texture->target != GL_TEXTURE_3D || depth == 1)) return level + 1;
        if (width > 1) width /= 2;
        if (height > 1) height /= 2;
        if (texture->target == GL_TEXTURE_3D && depth > 1) depth /= 2;
    }
    return level;
}

static int placeTexture(GlTexture *texture) {
    const Plane *first = &texture->levels[0][0];
    int faces = texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1, levels = levelsOf(texture);
    if (!levels || (faces == 6 && first->width != first->height) || (texture->target == GL_TEXTURE_3D && first->store == StoreDepth)) return 0;
    if (texture->card && texture->cardLevels == levels && texture->cardFormat == formatOf(first) && texture->cardSize[0] == first->width && texture->cardSize[1] == first->height && texture->cardSize[2] == first->depth && texture->isCardImage >= texture->isImage) {
        for (int face = 0; face < faces; face++) for (int level = 0; level < levels; level++) { Plane *plane = &texture->levels[face][level]; plane->card = texture->card; plane->slice = face; plane->level = level; }
        return 1;
    }
    useTextureHere(texture, 1);
    if (texture->card) forgetOnCard(texture->card, 0);
    texture->card = makeOnCard(first, texture->target == GL_TEXTURE_CUBE_MAP ? FacetCube : texture->target == GL_TEXTURE_3D ? FacetDeep : texture->target == GL_TEXTURE_2D_ARRAY ? FacetLayers : FacetFlat, levels, texture->isImage);
    if (!texture->card) return 0;
    texture->isCardImage = texture->isImage;
    texture->cardLevels = levels;
    texture->cardFormat = formatOf(first);
    texture->cardSize[0] = first->width; texture->cardSize[1] = first->height; texture->cardSize[2] = first->depth;
    return placeTexture(texture);
}

// What a color, the depth or the stencil is drawn to. 0: it cannot be there.
static int targetFor(Gl *gl, int which, FacetTarget *target, Plane **plane, int isSent) {
    int layer;
    if (!drawnPlane(gl, which, plane, &layer)) { *plane = NULL; return 1; }
    const Attachment *one = !gl->drawn ? NULL : which == -1 ? &gl->drawn->depth : which == -2 ? &gl->drawn->stencil : &gl->drawn->colors[gl->drawn->draws[which]];
    if (one && one->texture ? !placeTexture(one->texture) || (*plane)->card != one->texture->card : !placePlane(*plane)) return 0;
    if (isSent && !send(*plane)) return 0;
    *target = (FacetTarget){ (*plane)->card, (uint32_t)((*plane)->slice + layer), (uint32_t)(*plane)->level };
    return 1;
}

// What clearOne in Gl.c does. 0: it has to be done there.
int clearOnCard(Gl *gl, int which, const Word color[4], float depth, int stencil, int what) {
    FacetClearCommand command = { .what = (uint32_t)what, .depth = depth, .stencil = (uint32_t)stencil & 255, .stencilMask = (uint32_t)gl->stencil[0].writes & 255 };
    Plane *plane;
    if (!hasCard()) return 0;
    if (!targetFor(gl, what & 1 ? which : what & 2 ? -1 : -2, &command.target, &plane, 0)) return 0;
    if (!plane) return 1;
    int area[4] = { 0, 0, plane->width, plane->height }, all = (1 << plane->channels) - 1;
    if (gl->cuts) limitTo(area, gl->scissor);
    if (area[0] >= area[2] || area[1] >= area[3]) return 1;
    int isWhole = area[0] == 0 && area[1] == 0 && area[2] == plane->width && area[3] == plane->height && plane->depth == 1;
    command.mask = (uint32_t)(gl->colorMask & (plane->store == StoreDepth ? 15 : all));
    if (what & 1) {
        if (!command.mask) return 1;
        for (int channel = 0; channel < 4; channel++) command.color[channel] = color[channel].u;
        if ((int)command.mask == all && all != 15) { // what is not there reads as 0 and 1
            for (int channel = plane->channels; channel < 4; channel++) command.color[channel] = channel < 3 ? 0 : plane->store == StoreWholes ? 1 : 0x3F800000;
            command.mask = 15;
        }
    }
    if (what & 2 && !gl->writesDepth) return 1;
    // Nobody will see what was there before.
    if (!plane->isSent && isWhole && what & 1 && command.mask == 15) plane->isSent = 1;
    if (!plane->isSent && isWhole && what & 2 && !plane->stencil) plane->isSent = 1;
    if (!send(plane) || !makeRoom(sizeof command, 0)) return 0;
    for (int side = 0; side < 4; side++) command.area[side] = (uint32_t)area[side];
    ADD(command, FacetClear);
    plane->isOnCard = 1;
    return 1;
}

// Brings a picture there that may be a texture's. 0: it cannot be there.
static int placeAny(Gl *gl, Plane *plane) {
    if (plane == &gl->color || plane == &gl->depth) return placePlane(plane);
    for (Thing *thing = gl->things; thing; thing = thing->next) {
        if (thing->kind == ThingRenderbuffer && plane == &((GlRenderbuffer *)thing)->plane) return placePlane(plane);
        GlTexture *texture = (GlTexture *)thing;
        if (thing->kind == ThingTexture && plane >= &texture->levels[0][0] && plane < &texture->levels[0][0] + 6 * LEVELS) return placeTexture(texture) && plane->card == texture->card;
    }
    return 0;
}

static int addCopy(Plane *to, int toLayer, Plane *from, int fromLayer, const int area[4], const double start[2], const double step[2], enum FacetHow how) {
    FacetCopyCommand command = { .how = how, .channels = (uint32_t)to->channels };
    int isWhole = area[0] == 0 && area[1] == 0 && area[2] == to->width && area[3] == to->height && to->depth == 1 && !to->stencil;
    if (isWhole) to->isSent = 1;            // nobody will see what was there before
    if (!send(from) || !send(to) || !makeRoom(sizeof command, 0)) return 0;
    command.from = (FacetTarget){ from->card, (uint32_t)(from->slice + fromLayer), (uint32_t)from->level };
    command.to = (FacetTarget){ to->card, (uint32_t)(to->slice + toLayer), (uint32_t)to->level };
    for (int side = 0; side < 4; side++) command.area[side] = area[side];
    for (int axis = 0; axis < 2; axis++) { command.start[axis] = (float)start[axis]; command.step[axis] = (float)step[axis]; }
    ADD(command, FacetCopy);
    to->isOnCard = 1;
    countUse(from);
    countUse(to);
    return 1;
}

static int isOfKind(const Plane *plane, enum Store store) { return (plane->store == store) || (store != StoreDepth && store != StoreWholes && plane->store != StoreDepth && plane->store != StoreWholes); }
static int canCopy(const GlTexture *texture, const Plane *plane) { return texture->target != GL_TEXTURE_3D && plane->width <= 4096 && plane->height <= 4096; }

int copyOnCard(Gl *gl, Plane *to, int toLayer, Plane *from, int fromLayer, const int area[4], const double start[2], const double step[2], int isSmooth) {
    if (area[0] >= area[2] || area[1] >= area[3]) return 1;
    if (!hasCard() || !cardHost->canCopy || !isOfKind(from, to->store) || !placeAny(gl, from) || !placeAny(gl, to)) return 0;
    for (int axis = 0; axis < 2; axis++) { // all of it has to be there
        double one = start[axis] + area[axis] * step[axis], other = start[axis] + area[2 + axis] * step[axis], most = axis ? from->height : from->width;
        if (one < 0 || other < 0 || one > most || other > most) return 0;
    }
    return addCopy(to, toLayer, from, fromLayer, area, start, step, isSmooth && to->store != StoreWholes && to->store != StoreDepth ? FacetSmooth : FacetNearest) && flushCard();
}

void leaveOnCard(Gl *gl, Plane *plane, int layer) {
    FacetUnwantedCommand command = { .target = { plane->card, (uint32_t)(plane->slice + layer), (uint32_t)plane->level } };
    (void)gl;
    if (!plane->card || !plane->isOnCard || !hasCard() || !cardHost->canCopy || !makeRoom(sizeof command, 0)) return;
    ADD(command, FacetUnwanted);
}

int levelsOnCard(Gl *gl, GlTexture *texture, int base, int end) {
    static const double none[2];
    if (!hasCard() || !cardHost->canCopy || !canCopy(texture, &texture->levels[0][base]) || !placeAny(gl, &texture->levels[0][base]) || end > texture->cardLevels) return 0;
    for (int face = 0; face < (texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) for (int level = base + 1; level < end; level++) {
        Plane *plane = &texture->levels[face][level];
        const int area[4] = { 0, 0, plane->width, plane->height };
        for (int layer = 0; layer < plane->depth; layer++) if (!addCopy(plane, layer, plane - 1, layer, area, none, none, FacetHalved)) return 0;
    }
    return flushCard();
}

// The canvas for the page in that size, from the top. 0: it is to be made here.
int showOnCard(Gl *gl, uint32_t *pixels, int width, int height) {
    size_t row = (size_t)width * 4;
    if (!gl->color.isOnCard || !hasCard() || width < 1 || height < 1) return 0;
    int most = (int)((cardHost->size - COMMAND_ROOM - 64) / row);
    for (int first = 0, count; first < height; first += count) {
        count = height - first < most ? height - first : most;
        FacetPictureCommand command = { .name = gl->color.card, .hasAlpha = (uint32_t)gl->hasAlpha, .isWeakened = (uint32_t)gl->isWeakened, .width = (uint32_t)width, .height = (uint32_t)height, .firstRow = (uint32_t)first, .rowCount = (uint32_t)count, .isLast = gl->isShown && !gl->isKept };
        if (!makeRoom(sizeof command, row * (size_t)count + 16)) return 0;
        uint32_t place = command.place = take(row * (size_t)count, 16);
        ADD(command, FacetTakePicture);
        if (!flushCard()) return 0;
        memcpy(pixels + (size_t)first * (size_t)width, cardHost->memory + place, row * (size_t)count);
    }
    return 1;
}

int showStraight(Gl *gl) {
    uint32_t width = (uint32_t)gl->color.width, height = (uint32_t)gl->color.height;
    if (!gl->color.isOnCard || gl->hasAlpha || !hasCard() || !cardHost->isDirect) return 0;
    FacetCanvasCommand command = { .name = gl->color.card, .isWeakened = 1, .shownWidth = width, .shownHeight = height, .clip = { 0, 0, (int32_t)width, (int32_t)height }, .width = width, .height = height, .rowPixels = width, .isAim = 1, .isLast = !gl->isKept };
    if (!makeRoom(sizeof command, 0)) return 0;
    ADD(command, FacetShowCanvas);
    return flushCard();
}

int needsNoGround(const Image *image, int width, int height) { return !cardHost->isDirect && (!image->board->gl->hasAlpha || image->board->gl->isWeakened) && width >= image->bitmap.width && height >= image->bitmap.height; }
int isInSpace(const Image *image) { return image->board && image->board->gl; }
int isSeenThrough(const Image *image) { return image->board->gl->hasAlpha; }

int canShowCanvas(const Image *image) {
    const Gl *gl = image->board ? image->board->gl : NULL;
    return gl && cardHost && cardHost->aim && gl->color.isOnCard && gl->color.width == image->bitmap.width && gl->color.height == image->bitmap.height && hasCard();
}

static int addCanvas(const CanvasPlace *canvas, Area area, uint32_t rowPixels, int isAim, uint32_t place) {
    const Gl *gl = canvas->image->board->gl;
    FacetCanvasCommand command = { .name = gl->color.card, .ground = canvas->ground ? canvas->ground->name : 0, .hasAlpha = (uint32_t)gl->hasAlpha, .isWeakened = (uint32_t)gl->isWeakened, .shownWidth = (uint32_t)canvas->width, .shownHeight = (uint32_t)canvas->height,
        .groundPlace = { area.left - canvas->groundArea.left, area.top - canvas->groundArea.top }, .canvasPlace = { area.left - canvas->left, area.top - canvas->top },
        .clip = { canvas->clip.left - area.left, canvas->clip.top - area.top, canvas->clip.right - area.left, canvas->clip.bottom - area.top },
        .width = (uint32_t)(area.right - area.left), .height = (uint32_t)(area.bottom - area.top), .rowPixels = rowPixels, .isAim = (uint32_t)isAim, .place = place, .isLast = gl->isShown && !gl->isKept };
    command.groundColor = canvas->groundColor;
    size_t start = canvas->over ? (size_t)(canvas->over - (const uint32_t *)(const void *)cardHost->over) : 0;
    if (canvas->over && cardHost->isDirect) { command.overRow = 1; command.overPlace = (uint32_t)(start / (size_t)canvas->overRow) << 16 | (uint32_t)(start % (size_t)canvas->overRow); }
    else if (canvas->over) { command.overRow = (uint32_t)canvas->overRow; command.overPlace = (uint32_t)((const uint8_t *)canvas->over - cardHost->over); }
    ADD(command, FacetShowCanvas);
    return 1;
}

// Scripts have drawn a picture, which is to be shown next: what they draw after that begins with a clear canvas.
void beginCanvases(Document *document) {
    if (!cardHost || !cardHost->beginCanvas) return;
    for (Image *image = document->drawings; image; image = image->next) {
        Gl *gl = image->isChanged && image->board ? image->board->gl : NULL;
        if (!gl || !gl->color.isOnCard || gl->isKept) continue;
        gl->isShown = 1;
        flushCard();
        cardHost->beginCanvas(gl->color.card);
    }
}

int showCanvasOnCard(const CanvasPlace *canvas, const Area *straight, int count, Area aside, const Picture *picture, const Picture *part) {
    int hasAside = aside.left < aside.right && aside.top < aside.bottom;
    size_t row = (size_t)(aside.right - aside.left) * 4, bytes = hasAside ? row * (size_t)(aside.bottom - aside.top) : 0;
    if (!makeRoom((size_t)(count + 1) * sizeof(FacetCanvasCommand), bytes + 16)) return 0;
    // All of the canvas at once, if all of it is to be seen: the GPU can give that to the window while it draws. What is aside comes over it afterwards.
    Area whole = { canvas->left, canvas->top, canvas->left + canvas->width, canvas->top + canvas->height };
    if (count == 2 && cardHost->canCopy && straight[0].top <= straight[0].bottom && whole.left == straight[0].left && whole.right == straight[0].right && whole.top == straight[0].top
        && whole.bottom == (straight[1].top < straight[1].bottom ? straight[1].bottom : hasAside ? aside.bottom : straight[0].bottom)) { straight = &whole; count = 1; }
    for (int index = 0; index < count; index++) {
        const Area *area = &straight[index];
        if (area->left >= area->right || area->top >= area->bottom) continue;
        const uint8_t *first = (const uint8_t *)(rowAt(picture, area->top) + area->left), *end = (const uint8_t *)(rowAt(picture, area->bottom - 1) + area->right);
        if (first < cardHost->aim || end > cardHost->aim + cardHost->aimBytes) return 0;
        addCanvas(canvas, *area, picture->bytesPerRow / 4, 1, (uint32_t)(first - cardHost->aim));
    }
    uint32_t place = take(bytes, 16);
    if (hasAside) addCanvas(canvas, aside, (uint32_t)(row / 4), 0, place);
    if (!flushCard()) return 0;
    for (int line = aside.top; hasAside && line < aside.bottom; line++) memcpy(rowAt(part, line) + aside.left, cardHost->memory + place + row * (size_t)(line - aside.top), row);
    return 1;
}

// MARK: - Programs

static int32_t put(const void *from, size_t byteCount) { // room for it was made
    uint32_t place = take(byteCount, 16);
    if (byteCount) memcpy(cardHost->memory + place, from, byteCount);
    return (int32_t)place;
}

// Which of the textures of a draw a look goes into: those of one uniform that are looked at the same way. Images are counted by themselves.
static int unitOf(const Shader *shader, int index) {
    int count = 0;
    for (int one = 0; one <= index; one++) {
        const TextureUse *use = &shader->textures[one];
        int same = 0;
        if (isImageLook(use->kind) != isImageLook(shader->textures[index].kind)) continue;
        while (same < one && !(isImageLook(shader->textures[same].kind) == isImageLook(use->kind) && shader->textures[same].slot == use->slot && shader->textures[same].shape == use->shape && shader->textures[same].isShadow == use->isShadow && shader->textures[same].isWhole == use->isWhole)) same++;
        if (same == one) { if (one == index) return count; count++; } else if (one == index) return unitOf(shader, same);
    }
    return count;
}

static int describeShader(const GlProgram *program, int side, FacetShader *to) {
    const Shader *shader = program->shaders[side], *pixel = program->shaders[1];
    int links = 0, tables = 0;
    for (int index = 0; index < pixel->inputWords; index++) links += pixel->inputRegisters[index] >= 0;
    size_t bytes = (size_t)(shader->spreadCount * 2 + links) * 4 + (size_t)shader->textureCount * sizeof(FacetLook);
    int constantCount = shader->sameCount - shader->beforeCount;
    int32_t *table = malloc(bytes + 4);
    if (!table || links > 124) { free(table); return 0; }
    for (int index = 0; index < shader->spreadCount; index++) { table[tables++] = shader->spread[index].same; table[tables++] = shader->spread[index].to; }
    for (int index = 0; index < pixel->inputWords; index++) if (pixel->inputRegisters[index] >= 0) table[tables++] = side ? pixel->inputRegisters[index] : program->sources[index] >= 0 ? shader->outputRegisters[program->sources[index]] : -1;
    for (int index = 0; index < shader->textureCount; index++) {
        const TextureUse *use = &shader->textures[index];
        FacetLook look = { .unit = unitOf(shader, index), .shape = (int32_t)use->shape, .kind = (int32_t)use->kind, .isShadow = use->isShadow, .hasBias = isImageLook(use->kind) ? use->format : use->hasBias, .isWhole = use->isWhole, .level = use->level };
        if (look.unit >= (isImageLook(use->kind) ? FACET_IMAGES : FACET_TEXTURES)) { free(table); return 0; }
        for (int one = 0; one < 4; one++) { look.place[one] = use->place[one]; look.to[one] = use->to[one]; }
        for (int one = 0; one < 6; one++) look.slopes[one] = use->slopes[one];
        for (int one = 0; one < 3; one++) look.offset[one] = use->offset[one];
        memcpy((char *)(table + tables) + (size_t)index * sizeof look, &look, sizeof look);
    }
    *to = (FacetShader){ .steps = put(shader->steps, (size_t)shader->stepCount * sizeof(Step)), .stepCount = shader->stepCount, .registerCount = shader->registerCount, .uniformCount = shader->uniformWords, .sameCount = shader->sameCount,
        .tables = put(table, bytes), .spreadCount = shader->spreadCount, .linkCount = links, .lookCount = shader->textureCount, .pointSize = shader->pointSize, .depth = side ? shader->depth : -1, .discarded = shader->discarded,
        .isFront = shader->isFront, .pointPlace = { shader->pointPlace[0], shader->pointPlace[1] }, .number = shader->number, .instance = shader->instance,
        .constants = put(shader->sameStart, (size_t)constantCount * 4), .constantCount = constantCount };
    for (int axis = 0; axis < 4; axis++) { to->place[axis] = shader->place[axis]; to->fragPlace[axis] = shader->fragPlace[axis]; }
    for (int index = 0; index < FACET_COLORS * 4; index++) to->outputs[index] = side && index < shader->outputWords ? shader->outputRegisters[index] : -1;
    free(table);
    return 1;
}

static int placeProgram(GlProgram *program) {
    FacetProgramCommand command = { .name = ++card.names };
    size_t bytes = 4096;
    if (program->card) return 1;
    if (program->isRefused) return 0;
    program->isRefused = 1;
    for (int side = 0; side < 2; side++) { const Shader *shader = program->shaders[side]; bytes += (size_t)shader->stepCount * sizeof(Step) + (size_t)(shader->spreadCount * 2 + shader->sameCount + 128) * 4 + (size_t)shader->textureCount * sizeof(FacetLook); }
    flushCard();
    if (!makeRoom(sizeof command, bytes) || !describeShader(program, 0, &command.shaders[0]) || !describeShader(program, 1, &command.shaders[1])) return 0;
    memset(command.inputs, -1, sizeof command.inputs);
    const Shader *corner = program->shaders[0], *pixel = program->shaders[1];
    for (int index = 0; index < program->inputCount; index++) {
        const GlInput *input = &program->inputs[index];
        int rows = 0;
        for (const ShaderField *field = corner->inputs; field; field = field->next) if (field->slot == input->slot) rows = field->rows;
        for (int column = 0; column < input->columns; column++) for (int row = 0; row < rows; row++) command.inputs[input->location + column][row] = corner->inputRegisters[input->slot + column * rows + row];
    }
    for (int index = 0, link = 0; index < pixel->inputWords; index++) if (pixel->inputRegisters[index] >= 0) { if (program->isFlat[index]) command.flat[link / 32] |= 1u << link % 32; link++; }
    uint32_t name = command.name;
    ADD(command, FacetMakeProgram);
    if (!flushCard()) return 0;
    program->card = name;
    program->isRefused = 0;
    return 1;
}

// MARK: - Drawing

static uint32_t placeBuffer(GlBuffer *buffer) { // 0: it cannot be there
    if (buffer->card && buffer->isSent) return buffer->card;
    if (!buffer->length || !buffer->bytes || buffer->length > 1u << 30) return 0;
    if (!buffer->card) buffer->card = ++card.names;
    size_t most = (cardHost->size - COMMAND_ROOM) / 2;
    for (size_t offset = 0; offset < buffer->length;) {
        size_t count = buffer->length - offset < most ? buffer->length - offset : most;
        FacetBufferCommand command = { .name = buffer->card, .size = (uint32_t)buffer->length, .offset = (uint32_t)offset, .byteCount = (uint32_t)count };
        if (!makeRoom(sizeof command, count + 16)) return 0;
        command.place = (uint32_t)put(buffer->bytes + offset, count);
        ADD(command, FacetPutBuffer);
        offset += count;
    }
    buffer->isSent = 1;
    buffer->largest = 0;
    return buffer->card;
}

// Before it is read or changed here.
void useBufferHere(GlBuffer *buffer, int isChanged) {
    size_t most = buffer->isOnCard ? (cardHost->size - COMMAND_ROOM) / 2 : 1;
    for (size_t offset = 0; buffer->isOnCard && offset < buffer->length;) {
        size_t count = buffer->length - offset < most ? buffer->length - offset : most;
        FacetTakeBufferCommand command = { .name = buffer->card, .offset = (uint32_t)offset, .byteCount = (uint32_t)count };
        if (!makeRoom(sizeof command, count + 16)) break;
        uint32_t place = command.place = take(count, 16);
        ADD(command, FacetTakeBuffer);
        if (!flushCard()) break;
        memcpy(buffer->bytes + offset, cardHost->memory + place, count);
        offset += count;
    }
    buffer->isOnCard = 0;
    if (isChanged) buffer->isSent = 0;
}

static int describeTextures(Gl *gl, GlProgram *program, int side, const Bound *bounds, FacetTexture *to) {
    const Shader *shader = program->shaders[side];
    for (int index = 0; index < shader->textureCount; index++) {
        const TextureUse *use = &shader->textures[index];
        const Bound *bound = &bounds[index];
        if (isImageLook(use->kind) || !bound->isReady) continue;      // black
        GlTexture *texture = (GlTexture *)bound->texture;
        const Looking *looking = bound->looking;
        int base = texture->looking.base, isDepth = texture->levels[0][base].store == StoreDepth;
        if (use->isShadow != (isDepth && use->isShadow) || (use->isShadow && !looking->compares) || !placeTexture(texture) || bound->last >= texture->cardLevels) return 0;
        for (int face = 0; face < (use->shape == SamplerCube ? 6 : 1); face++) for (int level = base; level <= bound->last; level++) { if (!send(&texture->levels[face][level])) return 0; countUse(&texture->levels[face][level]); }
        FacetTexture *own = &to[unitOf(shader, index)];
        *own = (FacetTexture){ .name = texture->card, .minimum = (uint32_t)looking->minimum, .magnified = (uint32_t)looking->magnified, .wrap = { (uint32_t)looking->wrap[0], (uint32_t)looking->wrap[1], (uint32_t)looking->wrap[2] }, .compares = (uint32_t)looking->compares,
            .compareFunction = (uint32_t)looking->compareFunction, .base = (uint32_t)base, .last = (uint32_t)bound->last, .leastLevel = looking->leastLevel, .mostLevel = looking->mostLevel };
        if ((isDepth && !use->isShadow) || use->isWhole) own->magnified = own->minimum = GL_NEAREST;
    }
    (void)gl;
    return 1;
}

static int describeAttributes(const Gl *gl, const GlProgram *program, FacetAttribute *attributes) {
    for (int index = 0; index < program->inputCount; index++) {
        const GlInput *input = &program->inputs[index];
        int isWhole = !(input->type == GL_FLOAT || (input->type >= 0x8B50 && input->type <= 0x8B52) || input->columns > 1);
        for (int column = 0; column < input->columns; column++) {
            const GlArray *array = &gl->arrays->arrays[input->location + column];
            FacetAttribute *to = &attributes[input->location + column];
            memcpy(to->fixed, gl->fixed[input->location + column], sizeof to->fixed);
            if (!array->isOn) continue;
            int size = array->type == GL_BYTE || array->type == GL_UNSIGNED_BYTE ? 1 : array->type == GL_SHORT || array->type == GL_UNSIGNED_SHORT || array->type == GL_HALF_FLOAT ? 2 : 4;
            int isPacked = array->type == GL_INT_2101010 || array->type == GL_UNSIGNED_INT_2101010;
            if (array->type < GL_BYTE || (array->type > GL_FLOAT && array->type != GL_HALF_FLOAT && !isPacked) || !array->buffer || (cardHost->isDirect && isWhole != !!array->isWhole) || array->offset > 1u << 30) return 0;
            to->buffer = placeBuffer(array->buffer);
            if (!to->buffer) return 0;
            to->offset = (uint32_t)array->offset; to->stride = (uint32_t)(array->stride ? array->stride : isPacked ? 4 : array->size * size); to->divisor = (uint32_t)array->divisor;
            to->type = (uint32_t)array->type; to->size = (uint32_t)array->size; to->isNormal = (uint32_t)array->isNormal; to->isWhole = array->isWhole ? 1 : isWhole ? 2 : 0;
        }
    }
    return 1;
}

static void putNumbers(const GlProgram *program, int side, uint32_t *uniforms, uint32_t *same) { // room for them was made
    size_t uniformBytes = (size_t)(program->shaders[side]->uniformWords + 1) * 4, sameBytes = (size_t)(program->shaders[side]->sameCount + 1) * 4;
    *uniforms = take(uniformBytes, 256);
    memcpy(cardHost->memory + *uniforms, program->uniforms[side], uniformBytes);
    *same = take(sameBytes, 256);
    memcpy(cardHost->memory + *same, program->same[side], sameBytes);
}

// What captureCorners does once it knows that there is room for all. 0: it has to be done here.
int captureOnCard(Gl *gl, int first, int count, int copies, const int *outputs, const int *wide, int parts, const Bound *bounds) {
    GlProgram *program = gl->program;
    GlTransform *transform = gl->transform;
    static FacetCaptureCommand command;
    _Static_assert(CAPTURES == FACET_CAPTURES && CAPTURED_WORDS == FACET_CAPTURED_WORDS, "as many as there");
    if (!hasCard() || program->capturing < 0 || !placeProgram(program)) return 0;
    memset(&command, 0, sizeof command);
    if (!describeTextures(gl, program, 0, bounds, command.textures) || !describeAttributes(gl, program, command.attributes)) return 0;
    size_t corners = (size_t)count * (size_t)copies;
    int words = 0;
    for (int part = 0; part < parts; part++) {
        const GlPart *to = &transform->parts[part];
        size_t bytes = (size_t)wide[part] * 4;
        if (to->offset & 3) return 0;
        command.parts[part] = (FacetStorage){ placeBuffer(to->buffer), (uint32_t)(to->offset + transform->cornerCount * bytes), (uint32_t)(corners * bytes) };
        if (!command.parts[part].buffer) return 0;
        command.partWords[part] = (uint32_t)wide[part];
        words += wide[part];
    }
    for (int word = 0; word < words; word++) command.outputs[word] = outputs[word];
    command.program = program->card;
    command.first = (uint32_t)first; command.count = (uint32_t)count; command.copies = (uint32_t)copies;
    int isAsked = !program->capturing || cardHost->isDirect;        // the first time it is seen whether it can be done, and there each time
    if (isAsked) flushCard();       // so that what comes is only about this
    if (!makeRoom(sizeof command, (size_t)(program->shaders[0]->uniformWords + program->shaders[0]->sameCount + 2) * 4 + 1024)) return 0;
    putNumbers(program, 0, &command.uniforms, &command.same);
    ADD(command, FacetCapture);
    if (isAsked) {
        int isDone = flushCard();
        if (!cardHost->isDirect) program->capturing = isDone ? 1 : -1;
        if (!isDone) return 0;
    }
    for (int part = 0; part < parts; part++) { transform->parts[part].buffer->isOnCard = 1; transform->parts[part].buffer->largest = 0; }
    return 1;
}

static int hasLargest(const uint8_t *from, int elementType, size_t count) {
    for (size_t index = 0; index < count; index++) if (elementType == GL_UNSIGNED_BYTE ? from[index] == 255 : from[index * 2] == 255 && from[index * 2 + 1] == 255) return 1;
    return 0;
}

// Whether the largest index there can be is meant as a corner. A card would end the strip there. The buffer was placed.
static int usesLargest(const Gl *gl, int elementType, int count, size_t offset) {
    GlBuffer *elements = gl->arrays->elements;
    int isShort = elementType == GL_UNSIGNED_SHORT, looked = isShort ? 4 : 1;
    if (!elementType || elementType == GL_UNSIGNED_INT || gl->breaks) return 0;
    if (!(elements->largest & looked)) { // most have none, and then nobody has to look again
        useBufferHere(elements, 0);
        elements->largest |= looked | (hasLargest(elements->bytes, elementType, elements->length >> isShort) ? looked << 1 : 0);
    }
    if (!(elements->largest & looked << 1)) return 0;
    useBufferHere(elements, 0);
    return hasLargest(elements->bytes + offset, elementType, (size_t)count);
}

// Facet itself has to look at the indices of these, which it does before the GPU has written any.
static int readsIndices(const GlProgram *program, int mode, int elementType, size_t offset) {
    int isFlat = 0;
    for (int index = 0; index < program->shaders[1]->inputWords; index++) isFlat |= program->isFlat[index];
    return isFlat || mode == GL_LINE_LOOP || mode == GL_TRIANGLE_FAN || elementType == GL_UNSIGNED_BYTE || offset & 3;
}

// What drawGl does once it knows that there is something to draw. The numbers of the uniforms are
// prepared, and `bounds` has the textures of both shaders. 0: it has to be done here.
int drawOnCard(Gl *gl, int mode, int first, int count, int elementType, size_t offset, int copies, const int area[4], Bound *const bounds[2]) {
    GlProgram *program = gl->program;
    static FacetDrawCommand command;
    Plane *planes[COLORS] = { NULL }, *depth, *stencil;
    if (!hasCard() || (gl->query && !cardHost->canCount) || !placeProgram(program)) return 0;
    memset(&command, 0, sizeof command);
    for (int which = 0; which < COLORS; which++) {
        FacetTarget target;
        if (!targetFor(gl, which, &target, &planes[which], 1)) return 0;
        if (!planes[which]) continue;
        command.colors[which] = target;
        if (which * 4 < program->shaders[1]->outputWords) command.colorMask |= (uint32_t)(gl->colorMask & ((1 << planes[which]->channels) - 1)) << which * 4;
    }
    if (!targetFor(gl, -1, &command.depth, &depth, 1) || !targetFor(gl, -2, &command.stencil, &stencil, 1)) return 0;
    if (stencil && depth && stencil != depth) { // it has both in one, so one of them has to be of no use
        if (!gl->stencils) { stencil = NULL; command.stencil = (FacetTarget){ 0, 0, 0 }; } else if (!gl->tests) { depth = NULL; command.depth = (FacetTarget){ 0, 0, 0 }; } else return 0;
    }
    for (int side = 0; side < 2; side++) if (!describeTextures(gl, program, side, bounds[side], command.textures[side])) return 0;
    if (!describeAttributes(gl, program, command.attributes)) return 0;
    if (elementType) {
        if (!cardHost->isDirect && readsIndices(program, mode, elementType, offset)) useBufferHere(gl->arrays->elements, 0);
        command.elements = placeBuffer(gl->arrays->elements);
        if (!command.elements) return 0;
        command.breaks = !usesLargest(gl, elementType, count, offset);
    }
    command.program = program->card;
    command.mode = (uint32_t)mode; command.count = (uint32_t)count; command.first = (uint32_t)first; command.copies = (uint32_t)copies;
    command.elementType = (uint32_t)elementType; command.elementOffset = (uint32_t)offset;
    for (int index = 0; index < 4; index++) { command.viewport[index] = gl->viewport[index]; command.area[index] = area[index]; command.blendColor[index] = gl->blendColor[index]; }
    command.fromZero = (uint32_t)gl->fromZero;
    command.depthRange[0] = gl->depthRange[0]; command.depthRange[1] = gl->depthRange[1];
    command.offsets = (uint32_t)gl->offsets; command.offsetFactor = gl->offsetFactor; command.offsetUnits = gl->offsetUnits;
    command.culls = gl->culls ? (uint32_t)gl->culled : 0; command.front = (uint32_t)gl->front;
    command.depthFunction = gl->tests ? (uint32_t)gl->depthFunction : 0; command.writesDepth = (uint32_t)gl->writesDepth;
    command.blends = (uint32_t)gl->blends; command.fadesByAlpha = (uint32_t)gl->fadesByAlpha;
    for (int part = 0; part < 2; part++) { command.blendEquation[part] = (uint32_t)gl->blendEquation[part]; command.blendFrom[part] = (uint32_t)gl->blendFrom[part]; command.blendTo[part] = (uint32_t)gl->blendTo[part]; }
    command.hasStencil = gl->stencils && stencil;
    for (int side = 0; side < 2; side++) { const Stencil *own = &gl->stencil[side]; command.stencils[side] = (FacetStencil){ (uint32_t)own->function, (uint32_t)own->reference & 255, (uint32_t)own->reads & 255, (uint32_t)own->writes & 255, (uint32_t)own->fails, (uint32_t)own->depthFails, (uint32_t)own->passes }; }
    if (cardHost->canDraw && (!flushCard() || !cardHost->canDraw(&command))) return 0;
    size_t bytes = 1024;
    for (int side = 0; side < 2; side++) bytes += (size_t)(program->shaders[side]->uniformWords + program->shaders[side]->sameCount + 2) * 4 + 512;
    if (!makeRoom(sizeof command + sizeof(FacetForgetCommand), bytes)) return 0;
    for (int side = 0; side < 2; side++) putNumbers(program, side, &command.uniforms[side], &command.same[side]);
    if (gl->query && !gl->query->passed) {
        if (!gl->query->card) gl->query->card = spareCount ? spareNames[--spareCount] : ++card.names;
        FacetForgetCommand counted = { .name = gl->query->card };
        ADD(counted, FacetCountNext);
    }
    ADD(command, FacetDraw);
    for (int which = 0; which < COLORS; which++) if (planes[which]) { planes[which]->isOnCard = 1; countUse(planes[which]); }
    if (depth) { depth->isOnCard = 1; countUse(depth); }
    if (stencil) stencil->isOnCard = 1;
    return 1;
}

// MARK: - Something that moves on a page

void forgetCardPicture(CardPicture *there) {
    if (!there->name) return;
    forgetOnCard(there->name, 0);
    sendOn();
    *there = (CardPicture){ 0, 0, 0 };
}

int sendToCard(CardPicture *there, const uint32_t *pixels, size_t rowPixels, int width, int height, int first, int end) {
    size_t row = (size_t)width * 4;
    if (!hasCard() || width < 1 || height < 1 || width > 8192 || height > 8192) return 0;
    if (there->name && (there->width != width || there->height != height)) forgetCardPicture(there);
    if (!there->name) {
        FacetTextureCommand command = { .name = ++card.names, .shape = FacetFlat, .format = FacetBytes, .width = (uint32_t)width, .height = (uint32_t)height, .depth = 1, .levels = 1, .samples = 1 };
        if (!makeRoom(sizeof command, 0)) return 0;
        ADD(command, FacetMakeTexture);
        *there = (CardPicture){ command.name, width, height };
        first = 0; end = height;
    }
    int most = (int)((cardHost->size - COMMAND_ROOM - 64) / row);
    for (int count; first < end; first += count) {
        count = end - first < most ? end - first : most;
        FacetTexelsCommand command = { .name = there->name, .firstRow = (uint32_t)first, .rowCount = (uint32_t)count };
        if (!makeRoom(sizeof command, row * (size_t)count + 16)) return 0;
        command.place = take(row * (size_t)count, 16);
        for (int line = 0; line < count; line++) memcpy(cardHost->memory + command.place + row * (size_t)line, pixels + (size_t)(first + line) * rowPixels, row);
        ADD(command, FacetPutTexels);
    }
    return 1;
}

static void giveLook(const Flat *look, double left, double top, double fromLeft, double fromTop, float to[9]) { // both sides count from corners of their own
    const Flat before = { { 1, 0, left, 0, 1, top, 0, 0, 1 } }, after = { { 1, 0, -fromLeft, 0, 1, -fromTop, 0, 0, 1 } };
    Flat both = joinedFlat(look, &before);
    both = joinedFlat(&after, &both);
    for (int index = 0; index < 9; index++) to[index] = (float)both.v[index];
}

int showLayersOnCard(const Layers *layers, const Picture *picture) {
    static CardPicture shadowThere;
    static int isRefused;           // it could not be done once
    _Static_assert(LAYERS_MOST == FACET_LAYERS, "as many as there");
    const Area *area = &layers->area;
    const OtherShadow *shadow = layers->shadow;
    const uint8_t *start = (const uint8_t *)(rowAt(picture, area->top) + area->left), *end = (const uint8_t *)(rowAt(picture, area->bottom - 1) + area->right);
    int isAim = cardHost->aim && start >= cardHost->aim && end <= cardHost->aim + cardHost->aimBytes;
    size_t row = (size_t)(area->right - area->left) * 4;
    int most = isAim ? area->bottom - area->top : (int)((cardHost->size - COMMAND_ROOM - 64) / row);
    if (isRefused || most < 1) return 0;
    if (shadow) {
        int width = shadow->area.right - shadow->area.left, height = shadow->area.bottom - shadow->area.top;
        if (!sendToCard(&shadowThere, rowAt(&shadow->picture, shadow->area.top) + shadow->area.left, (size_t)width, width, height, 0, height)) return 0;
    }
    for (int top = area->top, bottom; top < area->bottom; top = bottom) {
        bottom = area->bottom - top < most ? area->bottom : top + most;
        FacetLayersCommand command = { .ground = layers->ground->name, .shadow = shadow ? shadowThere.name : 0, .keptCount = (uint32_t)layers->count, .groundPlace = { area->left - layers->groundArea.left, top - layers->groundArea.top },
            .width = (uint32_t)(area->right - area->left), .height = (uint32_t)(bottom - top), .rowPixels = isAim ? picture->bytesPerRow / 4 : (uint32_t)(area->right - area->left), .isAim = (uint32_t)isAim };
        for (int which = 0; which <= layers->count; which++) {
            const Area *seen = which < layers->count ? &layers->list[which].seen : &layers->shadowSeen;
            int32_t *to = which < layers->count ? command.keptArea[which] : command.shadowArea;
            to[0] = seen->left - area->left; to[1] = seen->top - top; to[2] = seen->right - area->left; to[3] = seen->bottom - top;
        }
        for (int which = 0; which < layers->count; which++) {
            const Layer *layer = &layers->list[which];
            command.kept[which] = layer->kept->name;
            command.strength[which] = (float)layer->strength / 255;
            giveLook(&layer->look, area->left, top, layer->area.left, layer->area.top, command.keptLook[which]);
        }
        if (shadow) {
            const Shape *shape = &shadow->shape;
            giveLook(&layers->shadowLook, area->left, top, shape->left, shape->top, command.shadowLook);
            command.shape[0] = (float)(shape->right - shape->left); command.shape[1] = (float)(shape->bottom - shape->top);
            for (int corner = 0; corner < 4 && shape->isRound; corner++) { command.across[corner] = (float)shape->across[corner]; command.down[corner] = (float)shape->down[corner]; }
            command.shadowPart = 1.0f / (float)shadow->step;
            command.shadowPlace[0] = (float)(shape->left / shadow->step - shadow->area.left); command.shadowPlace[1] = (float)(shape->top / shadow->step - shadow->area.top);
        }
        size_t bytes = isAim ? 0 : row * (size_t)(bottom - top);
        if (!makeRoom(sizeof command, bytes + 16)) return 0;
        command.place = isAim ? (uint32_t)(start - cardHost->aim) : take(bytes, 16);
        ADD(command, FacetShowLayers);
        if (!flushCard()) { isRefused = 1; return 0; }
        for (int line = top; line < bottom && !isAim; line++) memcpy(rowAt(picture, line) + area->left, cardHost->memory + command.place + row * (size_t)(line - top), row);
    }
    return 1;
}

// MARK: - Calculating

static int placeKernel(GlProgram *program) {
    const Shader *shader = program->shaders[0];
    FacetKernelCommand command = { .name = card.names + 1, .sharedWords = (uint32_t)shader->sharedWords, .storageCount = (uint32_t)shader->storageCount, .isThere = shader->isThere };
    size_t bytes = 4096 + (size_t)shader->stepCount * sizeof(Step) + (size_t)(shader->spreadCount * 2 + shader->sameCount + 128) * 4 + (size_t)shader->textureCount * sizeof(FacetLook);
    if (program->card) return 1;
    if (program->isRefused) return 0;
    program->isRefused = 1;
    card.names++;
    flushCard();
    if (!makeRoom(sizeof command, bytes) || !describeShader(program, 0, &command.shader)) return 0;
    for (int axis = 0; axis < 3; axis++) { command.group[axis] = shader->group[axis]; command.inGroup[axis] = shader->inGroup[axis]; command.groupCounts[axis] = shader->groupCounts[axis]; command.groupSize[axis] = (uint32_t)shader->groupSize[axis]; }
    uint32_t name = command.name;
    ADD(command, FacetMakeKernel);
    if (!flushCard()) return 0;         // the processor does it
    program->card = name;
    program->isRefused = 0;
    return 1;
}

// What computeGl does. 0: it has to be done there.
int computeOnCard(Gl *gl, const uint32_t counts[3], const Bound *bounds) {
    GlProgram *program = gl->program;
    const Shader *shader = program->shaders[0];
    FacetComputeCommand command = { .counts = { counts[0], counts[1], counts[2] } };
    if (!hasCard() || !placeKernel(program)) return 0;
    if (!describeTextures(gl, program, 0, bounds, command.textures)) return 0;
    for (int index = 0; index < shader->textureCount; index++) {
        const Bound *bound = &bounds[index];
        GlTexture *texture = (GlTexture *)bound->texture;
        if (!isImageLook(shader->textures[index].kind)) continue;
        if (!bound->isReady || !placeTexture(texture) || bound->last >= texture->cardLevels || (texture->target == GL_TEXTURE_3D && bound->layer >= 0)) return 0;
        for (int face = 0; face < (texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) if (!send(&texture->levels[face][bound->last])) return 0;
        command.images[unitOf(shader, index)] = (FacetImage){ texture->card, (uint32_t)bound->last, bound->layer < 0, bound->layer < 0 ? 0 : (uint32_t)bound->layer };
    }
    for (int index = 0; index < shader->storageCount; index++) {
        const GlPart *part = storageOf(gl, shader, index);
        if (!part || !part->buffer || part->offset >= part->buffer->length) continue;
        size_t length = part->buffer->length - part->offset;
        FacetStorage *storage = &command.storages[index];
        *storage = (FacetStorage){ placeBuffer(part->buffer), (uint32_t)part->offset, (uint32_t)(part->size && part->size < length ? part->size : length) };
        if (!storage->buffer) return 0;
    }
    size_t uniforms = (size_t)(shader->uniformWords + 1) * 4, same = (size_t)(shader->sameCount + 1) * 4;
    if (!makeRoom(sizeof command, uniforms + same + 1024)) return 0;
    command.program = program->card;
    command.uniforms = take(uniforms, 256);
    memcpy(cardHost->memory + command.uniforms, program->uniforms[0], uniforms);
    command.same = take(same, 256);
    memcpy(cardHost->memory + command.same, program->same[0], same);
    ADD(command, FacetCompute);
    if (cardHost->isDirect && !flushCard()) return 0;      // there it is seen whether it can be done
    for (int index = 0; index < shader->textureCount; index++) if (shader->textures[index].kind == LookPut) {
        GlTexture *texture = (GlTexture *)bounds[index].texture;
        for (int face = 0; face < (texture->target == GL_TEXTURE_CUBE_MAP ? 6 : 1); face++) texture->levels[face][bounds[index].last].isOnCard = 1;
    }
    for (int index = 0; index < shader->storageCount; index++) if (command.storages[index].buffer && shader->storages[index].isWritten) { GlBuffer *buffer = storageOf(gl, shader, index)->buffer; buffer->isOnCard = 1; buffer->largest = 0; }
    return 1;
}
