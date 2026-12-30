// transition and animation: what is on its way from one look to another. An element that is has a
// style of its own that is made again for every picture; only that is drawn again, nothing is laid out.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define PARTS 8                 // that can be under way at once
#define ANIMATIONS 4            // of one element
#define FRAMES 24               // of one animation

typedef struct { unsigned group; double start; Motion motion; Style *from; } Passage;       // start: negative until the next picture
typedef struct { Motion motion; double start; MotionFrame frames[FRAMES]; int frameCount, isOver, hasTold; double along; } Show;      // along: how long it has run
struct Moving {
    Node *node;
    const Style *aim;           // as it is to be
    Style *shown;               // as it is now
    Pool pools[2], frames, kept;        // of what is in `shown`, for this picture and the one before; of animations; and of where transitions came from
    int turn, isNew, isOutOfSight;
    double nextLook;            // when it is looked again whether it is in sight
    Passage passages[PARTS];
    int passageCount;
    Show shows[ANIMATIONS];
    int showCount;
    struct Moving *next;
};

// MARK: - Along the way

static double bezier(double a, double b, double t) { double u = 1 - t; return 3 * u * u * t * a + 3 * u * t * t * b + t * t * t; }

static double eased(const Ease *ease, double part) {
    if (part <= 0) return ease->steps && ease->jumpsFirst ? 1.0 / ease->steps : 0;
    if (part >= 1) return 1;
    if (ease->steps) return fmin(1, (floor(part * ease->steps) + (ease->jumpsFirst ? 1 : 0)) / ease->steps);
    if (ease->x1 == ease->y1 && ease->x2 == ease->y2) return part;
    double least = 0, most = 1, t = part;
    for (int turn = 0; turn < 24; turn++) { double x = bezier(ease->x1, ease->x2, t); if (fabs(x - part) < 1e-5) break; if (x < part) least = t; else most = t; t = (least + most) / 2; }
    return bezier(ease->y1, ease->y2, t);
}

static uint32_t mixedColor(uint32_t from, uint32_t to, double share) {
    double left = (from >> 24) * (1 - share), right = (to >> 24) * share, alpha = left + right;
    if (from == to) return to;
    uint32_t result = (uint32_t)(fmax(0, fmin(255, alpha)) + 0.5) << 24;
    for (int shift = 0; shift < 24 && alpha > 0; shift += 8) result |= (uint32_t)(fmax(0, fmin(255, ((from >> shift & 255) * left + (to >> shift & 255) * right) / alpha)) + 0.5) << shift;
    return result;
}
static double between(double from, double to, double share) { return from + (to - from) * share; }
static Length mixedLength(Length from, Length to, double share) { return from.isAuto || to.isAuto ? to : (Length){ between(from.pixels, to.pixels, share), between(from.percent, to.percent, share), 0 }; }

static const Shadow *mixedShadows(const Shadow *from, const Shadow *to, double share, uint32_t fromColor, uint32_t toColor, Pool *pool) {
    Shadow *first = NULL, **last = &first;
    while (from || to) {
        Shadow none = *(from ? from : to), *shadow = takeFromPool(pool, sizeof *shadow);
        none.x = none.y = none.softness = none.spread = 0; none.color = 0; none.hasColor = 1;
        const Shadow *one = from ? from : &none, *other = to ? to : &none;
        *shadow = (Shadow){ between(one->x, other->x, share), between(one->y, other->y, share), fmax(0, between(one->softness, other->softness, share)), between(one->spread, other->spread, share),
                            mixedColor(one->hasColor ? one->color : fromColor, other->hasColor ? other->color : toColor, share), 1, other->isInside, NULL };
        *last = shadow;
        last = &shadow->next;
        from = from ? from->next : NULL;
        to = to ? to->next : NULL;
    }
    return first;
}

static const Filter *mixedFilters(const Filter *from, const Filter *to, double share, Pool *pool) {
    Filter *first = NULL, **last = &first;
    for (const Filter *one = from, *other = to; one && other; one = one->next, other = other->next) if (one->kind != other->kind) return to;
    while (from || to) {
        Filter none = *(from ? from : to), *filter = takeFromPool(pool, sizeof *filter);
        none.amount = none.kind == FilterBlur || none.kind == FilterTurn || none.kind == FilterShadow || none.kind == FilterGray || none.kind == FilterInvert || none.kind == FilterSepia ? 0 : 1;
        none.x = none.y = 0;
        none.color &= 0xFFFFFF;
        const Filter *one = from ? from : &none, *other = to ? to : &none;
        *filter = (Filter){ other->kind, between(one->amount, other->amount, share), between(one->x, other->x, share), between(one->y, other->y, share), mixedColor(one->color, other->color, share), NULL };
        *last = filter;
        last = &filter->next;
        from = from ? from->next : NULL;
        to = to ? to->next : NULL;
    }
    return first;
}

static Backdrops mixedBackdrops(const Backdrops *from, const Backdrops *to, double share, Pool *pool) { // their places and sizes; pictures themselves jump
    if (from->count != to->count || !to->count) return share < 0.5 ? *from : *to;
    const Backdrops *near = share < 0.5 ? from : to;
    Backdrop *list = takeFromPool(pool, (size_t)to->count * sizeof *list);
    memcpy(list, near->list, (size_t)to->count * sizeof *list);
    for (int index = 0; index < to->count; index++) for (int axis = 0; axis < 2; axis++) {
        list[index].place[axis] = mixedLength(from->list[index].place[axis], to->list[index].place[axis], share);
        list[index].size[axis] = mixedLength(from->list[index].size[axis], to->list[index].size[axis], share);
        const Gradient *one = from->list[index].gradient, *other = to->list[index].gradient;
        if (axis || !one || !other || one->kind != other->kind || one->count != other->count || (one->angle < 0) != (other->angle < 0)) continue;
        Gradient *gradient = takeFromPool(pool, sizeof *gradient);
        *gradient = *other;
        gradient->angle = other->angle < 0 ? other->angle : between(one->angle, other->angle, share);
        for (int stop = 0; stop < other->count; stop++) { gradient->stops[stop].color = mixedColor(one->stops[stop].color, other->stops[stop].color, share); gradient->stops[stop].place = mixedLength(one->stops[stop].place, other->stops[stop].place, share); }
        list[index].gradient = gradient;
    }
    return (Backdrops){ list, to->count };
}

static uint32_t edgeColorOf(const Style *style, int side) { return style->borders[side].hasColor ? style->borders[side].color : style->color; }

// Gives `style` what belongs to a group, so far from one to the other. It may be one of the two.
static void blend(Style *style, const Style *from, const Style *to, unsigned group, double share, Pool *pool) {
    switch (group) {
    case GroupOpacity: style->opacity = fmax(0, fmin(1, between(fmin(1, from->opacity), fmin(1, to->opacity), share))); break;
    case GroupTurn: {
        int isTurned = from->turn || to->turn;
        for (int part = 0; part < 4; part++) style->ownMoves[part] = mixedSteps(from->ownMoves[part], to->ownMoves[part], share, pool);
        style->moves = joinedSteps(style->ownMoves, pool);
        for (int axis = 0; axis < 2; axis++) style->origin[axis] = mixedLength(from->origin[axis], to->origin[axis], share);
        style->turn = isTurned ? "" : NULL;         // it is a layer all the way
        settleMoves(style);
        break;
    }
    case GroupColor:
        style->ruling.color = mixedColor(from->ruling.hasColor ? from->ruling.color : from->color, to->ruling.hasColor ? to->ruling.color : to->color, share);
        style->fillColor = mixedColor(from->hasFillColor ? from->fillColor : from->color, to->hasFillColor ? to->fillColor : to->color, share);
        style->color = mixedColor(from->color, to->color, share);
        break;
    case GroupBackground: style->background = mixedColor(from->background, to->background, share); break;
    case GroupPictures: style->backdrop = mixedBackdrops(&from->backdrop, &to->backdrop, share, pool); break;
    case GroupEdges: for (int side = 0; side < 4; side++) { uint32_t color = mixedColor(edgeColorOf(from, side), edgeColorOf(to, side), share); style->borders[side].color = color; style->borders[side].hasColor = 1; } break;
    case GroupShadows: style->shadows = mixedShadows(from->shadows, to->shadows, share, from->color, to->color, pool); break;
    case GroupTextShadows: style->textShadows = mixedShadows(from->textShadows, to->textShadows, share, from->color, to->color, pool); break;
    case GroupFilters: for (int index = 0; index < 2; index++) style->filters[index] = mixedFilters(from->filters[index], to->filters[index], share, pool); break;
    case GroupOutline: style->outline.color = mixedColor(from->outline.isShown ? from->outline.color : to->outline.color & 0xFFFFFF, to->outline.color, share); style->outlineOffset = between(from->outlineOffset, to->outlineOffset, share); break;
    case GroupCorners: for (int corner = 0; corner < 4; corner++) { style->radius[corner] = mixedLength(from->radius[corner], to->radius[corner], share); style->radiusDown[corner] = mixedLength(from->radiusDown[corner], to->radiusDown[corner], share); } break;
    case GroupSight: style->isHidden = from->isHidden && to->isHidden ? 1 : from->isHidden == to->isHidden ? 0 : share >= 1 ? to->isHidden : 0; break;      // seen all the way
    default: break;
    }
}

static int isAlikeIn(const Style *one, const Style *other, unsigned group) {
    #define SAME(member) (memcmp(&one->member, &other->member, sizeof one->member) == 0)
    switch (group) {
    case GroupOpacity: return one->opacity == other->opacity;
    case GroupTurn: return SAME(moves) && SAME(origin);
    case GroupColor: return SAME(color) && SAME(fillColor) && SAME(hasFillColor);
    case GroupBackground: return SAME(background);
    case GroupPictures: return SAME(backdrop);
    case GroupEdges: for (int side = 0; side < 4; side++) if (edgeColorOf(one, side) != edgeColorOf(other, side)) return 0; return 1;
    case GroupShadows: return SAME(shadows);
    case GroupTextShadows: return SAME(textShadows);
    case GroupFilters: return SAME(filters);
    case GroupOutline: return SAME(outline) && SAME(outlineOffset);
    case GroupCorners: return SAME(radius) && SAME(radiusDown);
    case GroupSight: return SAME(isHidden);
    default: return 1;
    }
    #undef SAME
}

// MARK: - What is under way

static void setStyle(Node *node, const Style *style) {
    node->style = (Style *)style;
    for (Node *child = node->first; child; child = child->next) if (child->kind == NodeText) child->style = (Style *)style;
}

static Moving *movingOf(Document *document, Node *node, int isWanted) {
    Moving *moving = document->moving;
    while (moving && moving->node != node) moving = moving->next;
    if (moving || !isWanted) return moving;
    moving = calloc(1, sizeof *moving);
    if (!moving) return NULL;
    moving->shown = calloc(1, sizeof *moving->shown);
    if (!moving->shown) { free(moving); return NULL; }
    moving->node = node;
    moving->isNew = 1;
    moving->next = document->moving;
    return document->moving = moving;
}

static void dropPassages(Moving *moving) { while (moving->passageCount) free(moving->passages[--moving->passageCount].from); }

static void freeMoving(Moving *moving) {
    dropPassages(moving);
    emptyPool(&moving->pools[0]); emptyPool(&moving->pools[1]); emptyPool(&moving->frames); emptyPool(&moving->kept);
    free(moving->shown);
    free(moving);
}

void beginTransitions(Document *document, Node *node, const Style *old, const Style *now) {
    Moving *moving = movingOf(document, node, 0);
    if (!document->hasMovement || (!moving && !now->transitions.count)) return;
    const Style *seen = moving && !moving->isNew ? moving->shown : old;
    for (unsigned group = 1; group < GroupEnd; group <<= 1) {
        if (isAlikeIn(old, now, group)) continue;
        const Motion *motion = NULL;
        for (int index = 0; index < now->transitions.count; index++) if (now->transitions.list[index].groups & group) motion = &now->transitions.list[index];
        for (int index = 0; moving && index < moving->passageCount; index++) if (moving->passages[index].group == group) { free(moving->passages[index].from); moving->passages[index--] = moving->passages[--moving->passageCount]; }
        if (!motion || motion->duration + motion->delay <= 0 || isAlikeIn(seen, now, group)) continue;
        if (!moving && !(moving = movingOf(document, node, 1))) return;
        if (moving->passageCount == PARTS) return;
        if (!moving->passageCount) emptyPool(&moving->kept);
        Style *from = malloc(sizeof *from);
        if (!from) return;
        // What it is seen as may be in a pool that is emptied soon; what counts is copied.
        *from = *seen;
        Passage *passage = &moving->passages[moving->passageCount++];
        *passage = (Passage){ group, -1, *motion, from };
        if (seen == moving->shown) blend(from, seen, seen, group, 1, &moving->kept);
    }
}

int hasTransitions(const Document *document) { for (const Moving *moving = document->moving; moving; moving = moving->next) if (moving->passageCount) return 1; return 0; }

void doubtMoving(Document *document) { for (Moving *moving = document->moving; moving; moving = moving->next) moving->node->laidStyle = NULL; }

void holdMotions(Document *document) { for (Moving *moving = document->moving; moving; moving = moving->next) if (moving->aim && moving->node->style == moving->shown) setStyle(moving->node, moving->aim); }

void loseMotionStyles(Document *document) { // all styles are made anew
    for (Moving *moving = document->moving; moving; moving = moving->next) { dropPassages(moving); moving->aim = NULL; for (int index = 0; index < moving->showCount; index++) moving->shows[index].frameCount = 0; }
}

static void findShows(Document *document, Node *node) {
    const Style *style = node->style;
    Moving *moving = movingOf(document, node, style->animations.count > 0);
    if (!moving) return;
    Show shows[ANIMATIONS];
    int count = 0;
    for (int index = 0; index < style->animations.count && count < ANIMATIONS; index++) {
        const Motion *motion = &style->animations.list[index];
        if (!motion->name) continue;
        Show *show = &shows[count];
        memset(show, 0, sizeof *show);
        show->start = -1;
        for (int old = 0; old < moving->showCount; old++) if (moving->shows[old].motion.name && strcmp(moving->shows[old].motion.name, motion->name) == 0) { show->start = moving->shows[old].start; show->hasTold = moving->shows[old].hasTold; show->along = moving->shows[old].along; }
        show->motion = *motion;
        count++;
    }
    emptyPool(&moving->frames);
    for (int index = 0; index < count; index++) {
        const char *name = shows[index].motion.name;
        shows[index].motion.name = copyToPool(&moving->frames, name, strlen(name));
        shows[index].frameCount = readFrames(document, node, name, style, shows[index].frames, FRAMES, &moving->frames);
    }
    memcpy(moving->shows, shows, (size_t)count * sizeof *shows);
    moving->showCount = count;
}

// Where an animation is: how far in its frames, 0 to 1, or -1 if it does not show anything.
static double placeOfShow(const Document *document, Show *show, double now) {
    const Motion *motion = &show->motion;
    if (motion->isPaused) show->start = -1;     // it goes on from there
    else if (show->start >= 0) show->along = now - show->start;
    double since = show->along, turn, part;
    if (!document->hasMovement) since = motion->times > 1e6 ? -1 : 1e12;
    since -= document->hasMovement ? motion->delay : 0;
    show->isOver = 0;
    if (since < 0) { if (!(motion->fill & FILL_BEFORE) || !document->hasMovement) return -1; since = 0; }
    double whole = motion->duration * motion->times;
    if (motion->duration <= 0 || since >= whole) {
        show->isOver = 1;
        if (!(motion->fill & FILL_AFTER)) return -1;
        turn = ceil(motion->times) - 1;
        part = motion->times - turn;
    } else { turn = floor(since / motion->duration); part = since / motion->duration - turn; }
    int isBack = motion->direction == 1 || (motion->direction == 2 && fmod(turn, 2) >= 1) || (motion->direction == 3 && fmod(turn, 2) < 1);
    return isBack ? 1 - part : part;
}

static void applyShow(Moving *moving, const Show *show, double place, Pool *pool) {
    for (unsigned group = 1; group < GroupEnd; group <<= 1) {
        const MotionFrame *before = NULL, *after = NULL;
        for (int index = 0; index < show->frameCount; index++) {
            const MotionFrame *frame = &show->frames[index];
            if (!(frame->groups & group)) continue;
            if (frame->place <= place) before = frame; else if (!after) after = frame;
        }
        if (!before && !after) continue;
        double from = before ? before->place : 0, to = after ? after->place : 1, share = to > from ? (place - from) / (to - from) : 1;
        const Ease *ease = before && before->hasEase ? &before->ease : &show->motion.ease;
        if (!after && before->place >= 1) share = 0;
        blend(moving->shown, before ? before->style : moving->aim, after ? after->style : !after && before->place >= 1 ? before->style : moving->aim, group, eased(ease, share), pool);
    }
}

static int isOnlyMoved(const Moving *moving) { // never turned, or made larger
    if (moving->aim->isTurned) return 0;
    for (int index = 0; index < moving->passageCount; index++) if (moving->passages[index].from->isTurned) return 0;
    for (int index = 0; index < moving->showCount; index++) for (int frame = 0; frame < moving->shows[index].frameCount; frame++) if (moving->shows[index].frames[frame].style->isTurned) return 0;
    return 1;
}

static int hasMovingIn(const Document *document, const Node *node) {
    for (const Moving *moving = document->moving; moving; moving = moving->next) {
        if (!moving->passageCount && !moving->showCount) continue;
        for (const Node *around = moving->node->parent; around; around = around->parent) if (around == node) return 1;
    }
    return 0;
}

// Makes the style it has now. Whether there is more to come.
static int makeShown(const Document *document, Moving *moving, double now) {
    int isMoving = 0;
    moving->turn ^= 1;
    Pool *pool = &moving->pools[moving->turn];
    emptyPool(pool);
    *moving->shown = *moving->aim;
    for (int index = 0; index < moving->passageCount; index++) {
        Passage *passage = &moving->passages[index];
        double since = passage->start < 0 ? 0 : now - passage->start - passage->motion.delay, part = passage->motion.duration > 0 ? since / passage->motion.duration : since >= 0;
        blend(moving->shown, passage->from, moving->aim, passage->group, eased(&passage->motion.ease, part), pool);
        isMoving |= part < 1;
    }
    for (int index = 0; index < moving->showCount; index++) {
        Show *show = &moving->shows[index];
        double place = placeOfShow(document, show, now);
        if (place >= 0) applyShow(moving, show, place, pool);
        isMoving |= !show->isOver && !show->motion.isPaused && document->hasMovement;
    }
    moving->isNew = 0;
    // What else is on its way changes how it is drawn; this only where.
    unsigned groups = 0;
    for (int index = 0; index < moving->passageCount; index++) groups |= moving->passages[index].group;
    for (int index = 0; index < moving->showCount; index++) for (int frame = 0; frame < moving->shows[index].frameCount; frame++) groups |= moving->shows[index].frames[frame].groups;
    Style *shown = moving->shown;
    shown->hasOtherShadow = isMoving && groups & GroupShadows && groups & (GroupOpacity | GroupTurn) && !shown->filters[0] && !shown->mask.count && !shown->clipShape;
    for (const Shadow *shadow = shown->shadows; shadow; shadow = shadow->next) if (shadow->isInside) shown->hasOtherShadow = 0;
    if (shown->hasOtherShadow) groups &= ~(unsigned)GroupShadows;
    shown->isKept = isMoving && groups && !(groups & ~(unsigned)(GroupOpacity | GroupTurn | GroupSight));
    // While something in it is on its way too it would be drawn anew for every picture; moving it straight is less work.
    if (shown->isKept && !(groups & GroupOpacity) && isOnlyMoved(moving) && hasMovingIn(document, moving->node)) shown->isKept = 0;
    if (!shown->isKept) shown->hasOtherShadow = 0;
    if (shown->isKept && groups & GroupTurn) { shown->turn = ""; shown->isTurned = 1; shown->shift[0] = shown->shift[1] = (Length){ 0, 0, 0 }; }
    return isMoving;
}

void goOnWithMotions(Document *document) {
    if (document->hasAnimations) for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        if (node->kind != NodeElement || !node->style) continue;
        if (node->style->display == DisplayNone) { Moving *moving = movingOf(document, node, 0); if (moving) { moving->showCount = 0; dropPassages(moving); } }
        else if (node->style->animations.count || document->moving) { const Moving *moving = movingOf(document, node, 0); if (node->style->animations.count || moving) if (!moving || moving->aim != node->style) findShows(document, node); }
        for (int which = 0; which < 2; which++) { Node *part = node->generated[which]; if (part && part->style && (part->style->animations.count || movingOf(document, part, 0))) findShows(document, part); }
    }
    for (Moving **place = &document->moving; *place;) {
        Moving *moving = *place;
        Node *node = moving->node;
        if (!node->style || !isInDocument(document, node) || (!moving->passageCount && !moving->showCount)) {
            if (node->style == moving->shown) setStyle(node, moving->aim);
            // Things on the page may still have its style; the page is told by `looks`, or laid out again.
            if (document->looksCount < LOOKS_LIMIT && node->style) document->looks[document->looksCount++] = (NodeLooks){ node, node->style }; else document->wantsLayout = 1;
            moving->next = (*place)->next;
            *place = moving->next;
            moving->next = document->gone;
            document->gone = moving;
            continue;
        }
        moving->aim = node->style;
        makeShown(document, moving, document->motionTime);
        setStyle(node, moving->shown);
        place = &moving->next;
    }
}

void freeMotions(Document *document) {
    for (Moving *moving = document->moving, *next; moving; moving = next) { next = moving->next; freeMoving(moving); }
    for (Moving *moving = document->gone, *next; moving; moving = next) { next = moving->next; freeMoving(moving); }
    document->moving = document->gone = NULL;
}

// MARK: - On the page

static int *inside, insideCount;        // the items an element has on the page

static void findInside(const Page *page, const Node *node) {
    static int room;
    insideCount = 0;
    if (page->count > room) { free(inside); room = page->count + 256; inside = malloc((size_t)room * sizeof *inside); if (!inside) { room = 0; return; } }
    for (int index = 0; index < page->count; index++) {
        const Node *around = page->items[index].node;
        while (around && around != node) around = around->parent;
        if (around) inside[insideCount++] = index;
    }
}

// Where that is seen, from the window's upper left corner.
static Patch seenPart(const Page *page, const Node *node, double scroll) {
    Patch patch = { 1e9, 1e9, -1e9, -1e9 };
    double more = 0;
    for (int part = 0; part < insideCount; part++) {
        double edges[4];
        if (!seenPlace(&page->items[inside[part]], scroll, edges)) continue;
        patch.left = fmin(patch.left, edges[0]); patch.top = fmin(patch.top, edges[1]); patch.right = fmax(patch.right, edges[2]); patch.bottom = fmax(patch.bottom, edges[3]);
    }
    int isKnown = insideCount && patch.left < patch.right && seenKept(node, &page->items[inside[0]], scroll, (double *)&patch);
    _Static_assert(sizeof patch == 4 * sizeof(double) && offsetof(Patch, right) == 2 * sizeof(double), "left, top, right, bottom");
    for (const Node *around = isKnown ? node->parent : node; around; around = around->parent) if (around->style) for (const Filter *filter = around->style->filters[0]; filter; filter = filter->next) more += filter->kind == FilterBlur || filter->kind == FilterShadow ? filter->amount * 3 + fabs(filter->x) + fabs(filter->y) : 0;
    patch.left -= more; patch.top -= more; patch.right += more; patch.bottom += more;
    return patch;
}

static int isNotedOver;        // it is a canvas, whose own pixels are all that is new
static void addPatch(Patches *patches, const Node *node, Patch patch, double scroll, double height) {
    if (!isNotedOver) forgetOverAt(node, patch.left, patch.top, patch.right, patch.bottom);
    forgetBehindAt(node, insideCount ? inside[0] : 0, patch.left, patch.top, patch.right, patch.bottom);
    forgetAheadAt(patch.left, patch.top + scroll, patch.right, patch.bottom + scroll);
    if (patch.left >= patch.right || patch.bottom <= 0 || patch.top >= height) return;
    // With the one that becomes the least larger by it, if both together are hardly more to draw.
    double least = 1e18, own = (patch.right - patch.left) * (patch.bottom - patch.top);
    int nearest = -1;
    for (int index = 0; index < patches->count; index++) {
        const Patch *one = &patches->list[index];
        double more = (fmax(one->right, patch.right) - fmin(one->left, patch.left)) * (fmax(one->bottom, patch.bottom) - fmin(one->top, patch.top)) - (one->right - one->left) * (one->bottom - one->top);
        if (more < least) { least = more; nearest = index; }
    }
    if (nearest >= 0 && (patches->count == PATCH_LIMIT || least <= own + 400)) {
        Patch *one = &patches->list[nearest];
        one->left = fmin(one->left, patch.left); one->top = fmin(one->top, patch.top); one->right = fmax(one->right, patch.right); one->bottom = fmax(one->bottom, patch.bottom);
        return;
    }
    patches->list[patches->count++] = patch;
}

typedef struct { int hasOther, isTurned; } Order;      // what has to be done for all of the page

static unsigned layerOf(const Style *style) {
    unsigned bits = (style->opacity < 1 || style->isKept) | (style->turn != NULL) << 1 | (style->filters[0] != NULL) << 2 | (style->filters[1] != NULL) << 3 | (style->clipShape != NULL) << 4 | (style->mask.count > 0) << 5 | (unsigned)(style->hasLevel != 0) << 6 | (unsigned)(style->isIsolated != 0) << 7 | (unsigned)style->isKept << 8;
    return bits | (unsigned)(style->hasLevel ? style->level : 0) << 9;
}

static const Item *boxOf(const Page *page, const Node *node) {
    const Item *box = NULL;
    for (int part = 0; part < insideCount; part++) { const Item *item = &page->items[inside[part]]; if (item->node == node && (item->kind == ItemBox || (item->kind == ItemImage && !box))) { box = item; if (item->kind == ItemBox) break; } }
    return box;
}

// Has the items of an element look as its style says now. before: a copy of what it said.
static void changeItems(Document *document, Page *page, Node *node, const Style *before, const Style *old, Order *order) {
    const Style *style = node->style;
    for (int part = 0; part < insideCount; part++) {
        Item *item = &page->items[inside[part]];
        const Node *own = item->node;
        while (own && own != node && (own->kind == NodeText || (!own->name[0] && own != own->parent->generated[0] && own != own->parent->generated[1]))) own = own->parent;
        if (own != node) continue;
        if (item->style == old || item->node == node || item->node->style == style) { item->style = style; continue; }
        Style *copy = (Style *)item->style;     // of a text that stands on its own, or a list's mark
        copy->color = style->color; copy->fillColor = style->fillColor; copy->hasFillColor = style->hasFillColor; copy->decoration = style->decoration; copy->ruling = style->ruling; copy->textShadows = style->textShadows; copy->isHidden = style->isHidden; copy->isPassed = style->isPassed;
    }
    const Item *box = boxOf(page, node);
    if (box) {
        double wide = box->width, high = box->height, shift[2] = { pixelsOf(style->shift[0], wide), pixelsOf(style->shift[1], high) }, right = shift[0] - node->shifted[0], down = shift[1] - node->shifted[1];
        if (right != 0 || down != 0) {
            for (int part = 0; part < insideCount; part++) {
                Item *item = &page->items[inside[part]];
                item->x += right; item->y += down;
                Node *own = item->node;
                if (item->kind == ItemClip && own->clip) { Clip *clip = own->clip; clip->left += right; clip->right += right; clip->top += down; clip->bottom += down; }
                if (own->turned && (item->kind == ItemBox || item->kind == ItemImage) && own != node) order->isTurned = 1;
            }
            for (Node *own = node; own; own = nodeAfter(own, node)) { own->place.x += right; own->place.y += down; }
            node->shifted[0] = shift[0]; node->shifted[1] = shift[1];
        }
    }
    findBackdrops(document, node);
    if (layerOf(before) != layerOf(style)) order->hasOther = 1;
    else if (before->opacity != style->opacity) for (int index = 0; index < page->veilCount; index++) if (page->veils[index].owner == node) page->veils[index].opacity = fmax(0, fmin(1, style->opacity));
    if ((box || node->turned) && style->isTurned != (node->turned != NULL)) order->isTurned = order->hasOther = 1;
    else if (node->turned && box) {
        const Item *around = NULL;
        if (node->parent && node->parent->style->perspective > 0) for (int index = 0; index < page->count && !around; index++) if (page->items[index].kind == ItemBox && page->items[index].node == node->parent) around = &page->items[index];
        placeTurned(node, box, around);
    }
}

static void finishOrder(Document *document, Page *page, const Order *order) {
    if (order->isTurned) renewTurns(document, page);
    if (order->hasOther) orderItems(document, page);
    if (order->isTurned || order->hasOther) forgetOver();
}

void forgetLooks(Document *document) { // nothing on the page has an old style any more
    document->looksCount = 0;
    for (Moving *moving = document->gone, *next; moving; moving = next) { next = moving->next; freeMoving(moving); }
    document->gone = NULL;
}

void showLooks(Document *document, Page *page, double scroll, double height, Patches *patches) {
    Order order = { 0, 0 };
    for (int index = 0; index < document->looksCount; index++) {
        Node *node = document->looks[index].node;
        if (!node->style || !isInDocument(document, node)) continue;
        findInside(page, node);
        addPatch(patches, node, seenPart(page, node, scroll), scroll, height);
        const Item *own = NULL;
        for (int part = 0; part < insideCount && !own; part++) if (page->items[inside[part]].node == node || page->items[inside[part]].node->parent == node) own = &page->items[inside[part]];
        const Style before = own ? *own->style : *document->looks[index].old;
        changeItems(document, page, node, &before, own ? own->style : document->looks[index].old, &order);
        forgetKeptAround(node, 1);
        if (movingOf(document, node, 0)) order.hasOther = 1;     // its style was made anew in its old place
    }
    finishOrder(document, page, &order);
    for (int index = 0; index < document->looksCount; index++) if (document->looks[index].node->style) { findInside(page, document->looks[index].node); addPatch(patches, document->looks[index].node, seenPart(page, document->looks[index].node, scroll), scroll, height); }
    forgetLooks(document);
}

void showCanvases(Document *document, const Page *page, double scroll, double height, Patches *patches) {
    document->hasNewPixels = 0;
    for (Image *image = document->drawings; image; image = image->next) {
        if (!image->isChanged) continue;
        image->isChanged = 0;
        free(image->shown);
        image->shown = NULL;
        Node *node = image->video ? image->video : image->canvas;
        if (!isInDocument(document, node)) continue;
        insideCount = 0;            // nothing in a canvas or video is drawn, so there is only itself
        if (!inside) findInside(page, node);
        else for (int index = 0; index < page->count; index++) if (page->items[index].node == node) inside[insideCount++] = index;
        isNotedOver = noteOverCanvas(node);
        addPatch(patches, node, seenPart(page, node, scroll), scroll, height);
        isNotedOver = 0;
    }
}

int moveThings(Document *document, Page *page, double now, double scroll, double height, Patches *patches, void (*ended)(Node *node, int isAnimation)) {
    Order order = { 0, 0 };
    int isAny = 0, isSeen = 0;
    static Node *moved[256];
    int movedCount = 0;
    if (!document->hasMovement) return -1;
    document->motionTime = now;
    for (Moving *moving = document->moving; moving; moving = moving->next) {
        Node *node = moving->node;
        if (!moving->aim || !node->style) continue;
        for (int index = 0; index < moving->passageCount; index++) if (moving->passages[index].start < 0) moving->passages[index].start = now;
        for (int index = 0; index < moving->showCount; index++) if (moving->shows[index].start < 0 && !moving->shows[index].motion.isPaused) moving->shows[index].start = now - moving->shows[index].along;
        int isWaiting = 1;          // nothing has begun, or all is over
        for (int index = 0; index < moving->passageCount; index++) isWaiting = 0;
        for (int index = 0; index < moving->showCount; index++) if (!moving->shows[index].isOver && !moving->shows[index].motion.isPaused) isWaiting = 0;
        if (isWaiting) continue;
        isAny = 1;
        if (moving->isOutOfSight && now < moving->nextLook && !moving->passageCount) continue;
        findInside(page, node);
        Patch before = seenPart(page, node, scroll);
        const Style old = *moving->shown;
        int isMoving = makeShown(document, moving, now);
        for (int index = 0; index < moving->passageCount; index++) {
            Passage *passage = &moving->passages[index];
            if (now - passage->start < passage->motion.delay + passage->motion.duration) continue;
            free(passage->from);
            moving->passages[index--] = moving->passages[--moving->passageCount];
            if (ended) ended(node, 0);
        }
        for (int index = 0; index < moving->showCount; index++) if (moving->shows[index].isOver && !moving->shows[index].hasTold) { moving->shows[index].hasTold = 1; if (ended) ended(node, 1); }
        changeItems(document, page, node, &old, moving->shown, &order);
        forgetKeptAround(node, !old.isKept || !moving->shown->isKept || old.isHidden != moving->shown->isHidden || old.hasOtherShadow != moving->shown->hasOtherShadow);
        if (node->turned) node->turned->isMoving = isMoving;
        moving->isOutOfSight = before.bottom <= 0 || before.top >= height || before.left >= before.right;
        if (moving->isOutOfSight) moving->nextLook = now + 250; else isSeen = 1;
        addPatch(patches, node, before, scroll, height);
        if (movedCount < 256) moved[movedCount++] = node;
    }
    finishOrder(document, page, &order);
    for (int index = 0; index < movedCount; index++) { findInside(page, moved[index]); addPatch(patches, moved[index], seenPart(page, moved[index], scroll), scroll, height); }
    // What has arrived has an ordinary style again.
    for (Moving **place = &document->moving; *place;) {
        Moving *moving = *place;
        if (moving->passageCount || moving->showCount) { place = &moving->next; continue; }
        setStyle(moving->node, moving->aim);
        Order last = { 0, 0 };
        const Style old = *moving->shown;
        findInside(page, moving->node);
        changeItems(document, page, moving->node, &old, moving->shown, &last);
        finishOrder(document, page, &last);
        *place = moving->next;
        freeMoving(moving);
    }
    return !isAny ? -1 : isSeen ? 0 : 250;
}
