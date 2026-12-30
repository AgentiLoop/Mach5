// The pictures of a document: which ones it wants.
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define ADDRESS_LIMIT 2300

static int begins(const char *text, const char *start) { return strncmp(text, start, strlen(start)) == 0; }

static Image *askedImageAt(Document *document, const char *base, const char *reference, int asks) {
    char address[ADDRESS_LIMIT + 1];
    if (!document->address) return NULL;
    while (isBlank(*reference)) reference++;
    if (!*reference || *reference == '#') return NULL;
    int isInside = begins(reference, "data:"), isSafe = begins(document->address, "https:");
    if (!isInside) {
        if (!resolveAddress(base ? base : document->address, reference, address, ADDRESS_LIMIT)) return NULL;
        address[strcspn(address, "#")] = 0;
        if (begins(address, "http:") && isSafe) { memmove(address + 5, address + 4, strlen(address + 4) + 1); address[4] = 's'; }  // what is in a safe page comes as safely
        // A page of the web gets nothing of this computer's files.
        if (!begins(address, "http:") && !begins(address, "https:") && !(begins(address, "file:") && begins(document->address, "file:"))) return NULL;
        reference = address;
    }
    if (isInside) asks = 0;
    Image **place = &document->images;
    for (; *place; place = &(*place)->next) if ((*place)->asks == asks && strcmp((*place)->address, reference) == 0) return *place;
    Image *image = *place = takeFromPool(&document->pool, sizeof *image);
    image->address = copyToPool(&document->pool, reference, strlen(reference));
    image->asks = asks;
    if (begins(reference, "data:image/svg")) { // nobody has to fetch it
        Buffer text = { 0 };
        decodeInside(reference, &text);
        if (!text.length || !openDrawing(document, image, text.bytes, text.length)) image->state = ImageFailed;
        freeBuffer(&text);
    }
    return image;
}

Image *imageAt(Document *document, const char *base, const char *reference) {
    Image *image = askedImageAt(document, base, reference, 0);
    if (image) image->isNeeded = 1;
    return image;
}

void freeImages(Document *document) {
    for (int isDrawing = 0; isDrawing < 2; isDrawing++) for (Image *image = isDrawing ? document->drawings : document->images; image; image = image->next) {
        if (image->drawing && image->drawing->document != document) freeDocument(image->drawing->document);
        if (image->board) freeBoard(image);
        freeBitmap(&image->bitmap);
        free(image->shown);
        image->shown = NULL;
        image->drawing = NULL;
    }
    document->images = document->drawings = NULL;
}

// The one of a list like "small.png 400w, large.png 800w" that is sharp enough, and no larger than that.
static Image *pickImage(Document *document, const char *list, const char *sizes, double *density, int asks) {
    char best[ADDRESS_LIMIT + 1] = "";
    double wanted = document->scale > 1 ? document->scale : 1, found = 0, slot = 0;
    for (const char *from = list; *from;) {
        while (isBlank(*from) || *from == ',') from++;
        const char *to = from;
        while (*to && !isBlank(*to)) to++;
        size_t length = (size_t)(to - from);
        double own = 1;
        while (length && from[length - 1] == ',') length--;
        if (from + length == to) {
            while (isBlank(*to)) to++;
            char *end;
            double number = strtod(to, &end);
            if (end > to && *end == 'x') own = number;
            if (end > to && *end == 'w') { if (slot <= 0) slot = widthFromSizes(sizes); own = slot > 0 ? number / slot : 1; }
            to += strcspn(to, ",");
        }
        int isBetter = !found || (found < wanted * 0.95 ? own > found : own >= wanted * 0.95 && own < found);
        if (length && length < ADDRESS_LIMIT && own > 0 && isBetter) { memcpy(best, from, length); best[length] = 0; found = own; }
        from = to;
    }
    *density = found;
    return found ? askedImageAt(document, NULL, best, asks) : NULL;
}

static int canRead(const char *type) { return !type || isAmong(type, "image/png image/jpeg image/jpg image/gif image/webp image/apng image/svg+xml"); }

static Image *chooseImage(Document *document, Node *node) {
    const char *source = attributeOf(node, "src"), *list = attributeOf(node, "srcset"), *width = attributeOf(node, "width"), *height = attributeOf(node, "height");
    const char *permission = attributeOf(node, "crossorigin");
    int asks = !permission ? 0 : isSameWord(permission, "use-credentials") ? 2 : 1;
    Image *image = NULL;
    if (width && height && atoi(width) <= 1 && atoi(height) <= 1) return NULL;   // only there to count who comes
    if (node->parent && strcmp(node->parent->name, "picture") == 0) for (Node *other = node->parent->first; other && other != node && !image; other = other->next) {
        const char *media = other->kind == NodeElement ? attributeOf(other, "media") : NULL, *others = other->kind == NodeElement ? attributeOf(other, "srcset") : NULL;
        if (others && canRead(attributeOf(other, "type")) && (!media || mediaQueryHolds(media))) image = pickImage(document, others, attributeOf(other, "sizes"), &node->density, asks);
        if (image && image->state == ImageFailed) image = NULL;
    }
    if (!image && (!source || strncmp(source, "data:", 5) == 0)) { // a script would put the real one there
        const Node *next = node->next;
        while (next && next->kind != NodeElement) next = next->next;
        if (!next || strcmp(next->name, "noscript") != 0) {
            const char *later = attributeOf(node, "data-src"), *laterList = attributeOf(node, "data-srcset");
            if (!later) later = attributeOf(node, "data-lazy-src");
            if (!later) later = attributeOf(node, "data-original");
            if (later || laterList) { source = later; list = laterList; }
        }
    }
    if (!image && list) image = pickImage(document, list, attributeOf(node, "sizes"), &node->density, asks);
    if (image && image->state == ImageFailed && source) image = NULL;
    if (!image && source) { node->density = 1; image = askedImageAt(document, NULL, source, asks); }
    return image;
}

// MARK: - Drawing by scripts

static int sideOfCanvas(const Node *node, const char *name, int usual) {
    const char *said = attributeOf(node, name);
    char *end;
    long value = said ? strtol(said, &end, 10) : -1;
    return !said || end == said || value < 0 ? usual : value > 16384 ? 16384 : (int)value;
}

void sizeCanvas(Document *document, Node *node) {
    Image *image = node->image;
    if (!image || !image->canvas) return;
    freeBitmap(&image->bitmap);
    image->bitmap.width = image->bitmap.columns = sideOfCanvas(node, "width", 300);
    image->bitmap.height = image->bitmap.rows = sideOfCanvas(node, "height", 150);
    image->isForeign = 0;
    if (image->board) { openCanvas(image); emptyBoard(image); }
    touchCanvas(document, image);
}

int openCanvas(Image *image) {
    Bitmap *bitmap = &image->bitmap;
    double count = (double)bitmap->width * bitmap->height;
    if (!bitmap->pixels && count <= 64e6) bitmap->pixels = calloc((size_t)count + 1, sizeof *bitmap->pixels);
    return bitmap->pixels != NULL;
}

void touchCanvas(Document *document, Image *image) { image->isChanged = document->hasNewPixels = 1; }

Image *imageOf(Document *document, Node *node) {
    if (node->image && node->image->isAway) { node->image->isAway = 0; node->image->next = document->drawings; document->drawings = node->image; }
    if (node->hasChosenImage) return node->image;
    if (node->isSvg) { // a drawing in the page; what is in one is its own business
        node->hasChosenImage = 1;
        if (strcmp(node->name, "svg") != 0 || (node->parent && node->parent->isSvg && strcmp(node->parent->name, "foreignObject") != 0)) return NULL;
        if (!node->image) {
            Image *image = node->image = takeFromPool(&document->pool, sizeof *image);
            image->address = "";
            image->state = ImageHere;
            image->drawing = takeFromPool(&document->pool, sizeof *image->drawing);
            *image->drawing = (Drawing){ .document = document, .host = document, .root = node };
            image->next = document->drawings;
            document->drawings = image;
            node->density = 1;
        }
        measureDrawing(node->image);
        return node->image;
    }
    if (pagesHaveScripts && strcmp(node->name, "canvas") == 0) {
        Image *image = node->image = takeFromPool(&document->pool, sizeof *image);
        image->address = "";
        image->state = ImageHere;
        image->canvas = node;
        image->next = document->drawings;
        document->drawings = image;
        node->hasChosenImage = 1;
        node->density = 1;
        sizeCanvas(document, node);
        return image;
    }
    if (pagesHaveScripts && strcmp(node->name, "video") == 0) {
        Image *image = node->image = takeFromPool(&document->pool, sizeof *image);
        image->address = "";
        image->state = ImageHere;
        image->video = node;
        image->bitmap.width = image->bitmap.columns = 300;
        image->bitmap.height = image->bitmap.rows = 150;
        image->bitmap.isOpaque = 1;
        image->next = document->drawings;
        document->drawings = image;
        node->hasChosenImage = 1;
        node->density = 1;
        return image;
    }
    if (strcmp(node->name, "iframe") == 0) {
        Image *image = node->image = takeFromPool(&document->pool, sizeof *image);
        image->address = "";
        image->state = ImageHere;
        image->bitmap.width = image->bitmap.columns = 300;
        image->bitmap.height = image->bitmap.rows = 150;
        image->bitmap.isOpaque = 1;
        image->next = document->drawings;
        document->drawings = image;
        node->hasChosenImage = 1;
        node->density = 1;
        return image;
    }
    int isImage = strcmp(node->name, "img") == 0;
    if (!isImage && strcmp(node->name, "input") == 0) { const char *type = attributeOf(node, "type"); isImage = type && isSameWord(type, "image"); }
    node->hasChosenImage = 1;
    if (isImage && document->address) node->image = chooseImage(document, node);
    if (node->image) {
        const char *loading = attributeOf(node, "loading");
        node->image->isContent = 1;
        if (!loading || !isSameWord(loading, "lazy")) node->image->isNeeded = 1;
    }
    return node->image;
}
