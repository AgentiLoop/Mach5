// Text of a page that is selected, to be copied.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

static int isText(const Item *item) { return item->kind == ItemText && item->number >= 0 && !item->style->isHidden; }

TextPlace textPlaceAt(const Page *page, double x, double y, double scroll) {
    const Item *nearest = NULL;
    double least = 0;
    for (int index = 0; index < page->count; index++) {
        const Item *item = &page->items[index];
        if (!isText(item)) continue;
        double at = item->isFixed ? y - scroll : y, top = item->y - ascentOf(&item->style->font), bottom = item->y + descentOf(&item->style->font);
        if (item->clip && (item->x >= item->clip->right || item->x + item->width <= item->clip->left || top >= item->clip->bottom || bottom <= item->clip->top)) continue;
        double down = at < top ? top - at : at > bottom ? at - bottom : 0, across = x < item->x ? item->x - x : x > item->x + item->width ? x - item->x - item->width : 0, distance = down * 1000 + across;
        if (!nearest || distance <= least) { nearest = item; least = distance; }
    }
    if (!nearest) return (TextPlace){ -1, 0 };
    double here = nearest->x;
    const char *text = nearest->text, *end = text + nearest->length;
    while (text < end) {
        const char *before = text;
        unsigned character = nextCharacter(&text);
        double advance = character == '\t' ? 8 * advanceOf(&nearest->style->font, ' ') : advanceOf(&nearest->style->font, character) + nearest->style->letterSpacing;
        if (x < here + advance / 2) return (TextPlace){ nearest->number, (int)(before - nearest->text) };
        here += advance;
    }
    return (TextPlace){ nearest->number, nearest->length };
}

const Node *blockAround(const Node *node) {
    if (node->kind == NodeText) node = node->parent;
    while (node->parent && (node->style->display == DisplayInline || node->style->display == DisplayContents)) node = node->parent;
    return node;
}

// The texts in their order; how many. To be freed.
static const Item **textsOf(const Page *page, int *count) {
    int most = 0;
    for (int index = 0; index < page->count; index++) if (page->items[index].kind == ItemText && page->items[index].number >= most) most = page->items[index].number + 1;
    const Item **texts = calloc((size_t)most + 1, sizeof *texts);
    *count = texts ? most : 0;
    for (int index = 0; texts && index < page->count; index++) if (isText(&page->items[index])) texts[page->items[index].number] = &page->items[index];
    return texts;
}

void selectAround(Page *page, TextPlace place, int isBlock) {
    int count;
    const Item **texts = textsOf(page, &count);
    page->isSelected = 0;
    if (place.number >= 0 && place.number < count && texts[place.number]) {
        int from = place.number, to = from;
        const Node *block = blockAround(texts[from]->node);
        // Parts of a word that look different are beside each other without a space.
        while (from > 0 && texts[from - 1] && blockAround(texts[from - 1]->node) == block && (isBlock || (texts[from]->lead <= 0 && fabs(texts[from - 1]->y - texts[from]->y) < 1))) from--;
        while (to + 1 < count && texts[to + 1] && blockAround(texts[to + 1]->node) == block && (isBlock || (texts[to + 1]->lead <= 0 && fabs(texts[to + 1]->y - texts[to]->y) < 1))) to++;
        page->selection[0] = (TextPlace){ from, 0 };
        page->selection[1] = (TextPlace){ to, texts[to]->length };
        page->isSelected = 1;
    }
    free(texts);
}

void selectAll(Page *page) {
    int count;
    const Item **texts = textsOf(page, &count);
    page->isSelected = count > 0;
    page->selection[0] = (TextPlace){ 0, 0 };
    page->selection[1] = (TextPlace){ count - 1, count && texts[count - 1] ? texts[count - 1]->length : 0 };
    free(texts);
}

// Whether a line was ended between two texts.
static int hasBreak(const Node *from, const Node *to) {
    for (int steps = 0; from && from != to && steps < 40; steps++) { if (from->kind == NodeElement && strcmp(from->name, "br") == 0) return 1; from = nodeAfter(from, NULL); }
    return 0;
}

void selectedText(const Page *page, Buffer *text) {
    int count;
    addToBuffer(text, "", 0);
    if (!page->isSelected) return;
    const Item **texts = textsOf(page, &count), *last = NULL;
    TextPlace from = page->selection[0], to = page->selection[1];
    if (to.number < from.number || (to.number == from.number && to.byte < from.byte)) { TextPlace swap = from; from = to; to = swap; }
    for (int number = from.number < 0 ? 0 : from.number; number <= to.number && number < count; number++) {
        const Item *item = texts[number];
        if (!item) continue;
        int start = number == from.number ? from.byte : 0, end = number == to.number ? to.byte : item->length;
        if (start > item->length) start = item->length;
        if (end > item->length) end = item->length;
        if (last) {
            double down = item->y - last->y;
            int isSameLine = fabs(down) < last->style->font.size * 0.7;
            if (blockAround(item->node) != blockAround(last->node)) addToBuffer(text, isSameLine ? "\t" : "\n", 1);
            else if (!isSameLine && item->style->whiteSpace >= SpacePre) {
                int lines = (int)(down / (ascentOf(&item->style->font) + descentOf(&item->style->font)) + 0.5);
                for (int line = 0; line < (lines < 1 ? 1 : lines > 20 ? 20 : lines); line++) addToBuffer(text, "\n", 1);
            } else if (!isSameLine) addToBuffer(text, last->node != item->node && hasBreak(last->node, item->node) ? "\n" : " ", 1);
            else if (item->lead > 0) addToBuffer(text, " ", 1);
        }
        if (end > start) addToBuffer(text, item->text + start, (size_t)(end - start));
        last = item;
    }
    free(texts);
}
