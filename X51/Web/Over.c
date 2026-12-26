// What is above a canvas that a GPU draws: a picture of its own, kept where the GPU can read it and seen through where there is
// nothing. So the canvas and what is over it get into the window in one step, and only what has changed is painted again.
// Here it is known what that is; Paint.c paints it (paintOver).
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Paint.h"

#define MOST_ITEMS 4000             // with more it is not worth to look at each

Over over = { .isAll = 1 };
typedef struct { uint64_t sum; double edges[4]; int isSeen; } Mark;     // what an item looked like, and where, after the last layout
static Mark *marks;
static int markCount = -1;          // -1: nobody has looked
static uint64_t veilSum;
static unsigned always;             // for what is another each time

void forgetOver(void) { over.isAll = 1; over.count = over.canvasCount = 0; }

static int isNoted(const Node *node) { for (int index = 0; index < over.canvasCount; index++) if (over.canvases[index] == node) return 1; return 0; }
int noteOverCanvas(const Node *node) {
    if (!over.pixels || over.isAll || node == over.node) return 0;
    if (isNoted(node)) return 1;
    if (over.canvasCount == (int)(sizeof over.canvases / sizeof over.canvases[0])) return 0;
    over.canvases[over.canvasCount++] = node;
    return 1;
}

static void addPart(Area part) {
    double least = 1e18;
    int nearest = -1;
    if (over.isAll || part.left >= part.right || part.top >= part.bottom) return;
    double own = (double)(part.right - part.left) * (part.bottom - part.top);
    // With the one that becomes the least larger by it, if both together are hardly more to draw.
    for (int index = 0; index < over.count; index++) {
        const Area *one = &over.list[index];
        double more = (fmax(one->right, part.right) - fmin(one->left, part.left)) * (fmax(one->bottom, part.bottom) - fmin(one->top, part.top)) - (double)(one->right - one->left) * (one->bottom - one->top);
        if (more < least) { least = more; nearest = index; }
    }
    if (nearest >= 0 && (over.count == OVER_PARTS || least <= own + 1600)) {
        Area *one = &over.list[nearest];
        *one = (Area){ one->left < part.left ? one->left : part.left, one->top < part.top ? one->top : part.top, one->right > part.right ? one->right : part.right, one->bottom > part.bottom ? one->bottom : part.bottom };
        return;
    }
    over.list[over.count++] = part;
}

void forgetOverAt(const Node *node, double left, double top, double right, double bottom) { // points in the window
    int scale = over.scale;
    if (!over.pixels || over.isAll || (node && node == over.node) || !(left < right) || !(top < bottom)) return;
    addPart((Area){ (int)fmax(0, floor(left * scale) - 2), (int)fmax(0, floor(top * scale) - 2), (int)fmin(over.width, ceil(right * scale) + 2), (int)fmin(over.height, ceil(bottom * scale) + 2) });
}

// MARK: - After a layout

static uint64_t summed(uint64_t sum, const void *bytes, size_t count) {
    const uint8_t *from = bytes;
    for (; count >= 8; count -= 8, from += 8) { uint64_t word; memcpy(&word, from, 8); sum = (sum ^ word) * 0x9E3779B97F4A7C15u; sum ^= sum >> 32; }
    for (; count; count--) sum = (sum ^ *from++) * 0x100000001B3u;
    return sum;
}

static uint64_t sumOf(const Item *item) {
    const double numbers[] = { item->kind, item->x, item->y, item->width, item->height, item->lead, item->isCutLeft, item->isCutRight, item->isFixed, stylesMade };
    const void *own[] = { item->style, item->stick };
    uint64_t sum = summed(summed(0xCBF29CE484222325u, numbers, sizeof numbers), own, sizeof own);
    if (item->text) sum = summed(sum, item->text, (size_t)item->length);
    if (item->clip) sum = summed(sum, item->clip, sizeof *item->clip);
    for (const Turned *turned = item->turned; turned; turned = turned->outer) { sum = summed(sum, &turned->forth, sizeof turned->forth); if (turned->clip) sum = summed(sum, turned->clip, sizeof *turned->clip); }
    if (item->kind > ItemText) { always++; sum = summed(sum, &always, sizeof always); }     // what is in it is not known here
    const Image *image = item->kind == ItemImage ? item->node->image : NULL;
    if (image && image->drawing) {
        uint64_t drawn = drawingSum(image->drawing);
        if (!drawn) { always++; sum = summed(sum, &always, sizeof always); }
        sum = summed(sum, &drawn, sizeof drawn);
    } else if (image) {
        const void *what[] = { image, image->board ? NULL : image->bitmap.pixels };
        sum = summed(sum, what, sizeof what);
        sum = summed(sum, &image->state, sizeof image->state);
    }
    return sum;
}

void compareOver(const Page *page) {
    if (!over.pixels) return;
    uint64_t veils = page->veilCount;
    int hasFilter = 0, first = 0, end, before = markCount;
    Mark *fresh = page->count <= MOST_ITEMS ? malloc((size_t)(page->count + 1) * sizeof *fresh) : NULL;
    if (!fresh) { free(marks); marks = NULL; markCount = -1; forgetOver(); return; }
    for (int index = 0; index < page->veilCount; index++) {
        const Veil *veil = &page->veils[index];
        const double numbers[] = { veil->first, veil->end, veil->opacity };
        veils = summed(veils, numbers, sizeof numbers);
        if (veil->node && veil->node->style->filters[0]) hasFilter = 1;
    }
    for (int index = 0; index < page->count; index++) {
        fresh[index].sum = sumOf(&page->items[index]);
        fresh[index].isSeen = seenPlace(&page->items[index], over.scroll, fresh[index].edges);
    }
    if (before < 0 || veils != veilSum) forgetOver();
    else if (!over.isAll) {
        int least = before < page->count ? before : page->count;
        while (first < least && marks[first].sum == fresh[first].sum) first++;
        for (end = 0; end < least - first && marks[before - 1 - end].sum == fresh[page->count - 1 - end].sum;) end++;
        int isSame = before == page->count;
        for (int turn = 0; turn < 2; turn++) {
            const Mark *list = turn ? fresh : marks;
            for (int index = first, last = (turn ? page->count : before) - end; index < last; index++) {
                if (isSame && marks[index].sum == fresh[index].sum) continue;
                if (list[index].isSeen) { if (hasFilter) forgetOver(); else forgetOverAt(NULL, list[index].edges[0], list[index].edges[1], list[index].edges[2], list[index].edges[3]); }
            }
        }
    }
    free(marks);
    marks = fresh;
    markCount = page->count;
    veilSum = veils;
}
