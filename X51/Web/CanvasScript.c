// What scripts draw with on a <canvas>: Page.js keeps how it is drawn, and here it is done.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Gl.h"
#include "Script.h"

#define ASK(name) static JSValue name(JSContext *context, JSValueConst this, int count, JSValueConst *values)

int numberAt(JSContext *context, int count, JSValueConst *values, int index) {
    int32_t number = 0;
    if (index >= count) return 0;
    if (JS_ToInt32(context, &number, values[index]) < 0) JS_FreeValue(context, JS_GetException(context));
    return number;
}
double realAt(JSContext *context, int count, JSValueConst *values, int index) {
    double number = 0;
    if (index >= count) return 0;
    if (JS_ToFloat64(context, &number, values[index]) < 0) JS_FreeValue(context, JS_GetException(context));
    return number;
}

uint8_t *bytesOfValue(JSContext *context, JSValueConst value, size_t *length) {
    *length = 0;
    if (!JS_IsObject(value)) return NULL;
    size_t offset = 0, size = 0, unit = 0, whole = 0;
    JSValue buffer = JS_UNDEFINED;
    if (JS_GetTypedArrayType(value) >= 0) buffer = JS_GetTypedArrayBuffer(context, value, &offset, &size, &unit);
    else {
        uint8_t *bytes = JS_GetArrayBuffer(context, length, value);
        if (bytes || !JS_HasException(context)) return bytes;
        JS_FreeValue(context, JS_GetException(context));
        // A DataView.
        JSValue parts[2] = { JS_GetPropertyStr(context, value, "byteOffset"), JS_GetPropertyStr(context, value, "byteLength") };
        double numbers[2] = { realAt(context, 2, (JSValueConst *)parts, 0), realAt(context, 2, (JSValueConst *)parts, 1) };
        JS_FreeValue(context, parts[0]); JS_FreeValue(context, parts[1]);
        if (!(numbers[0] >= 0) || !(numbers[1] >= 0) || numbers[0] + numbers[1] > 4e9) return NULL;
        offset = (size_t)(uint32_t)numbers[0]; size = (size_t)(uint32_t)numbers[1];
        buffer = JS_GetPropertyStr(context, value, "buffer");
    }
    uint8_t *bytes = JS_IsObject(buffer) ? JS_GetArrayBuffer(context, &whole, buffer) : NULL;
    if (JS_HasException(context)) JS_FreeValue(context, JS_GetException(context));
    JS_FreeValue(context, buffer);      // `value` keeps it
    if (!bytes || offset > whole || size > whole - offset) return NULL;
    *length = size;
    return bytes + offset;
}

// Whether a picture came from where the page did: another site's is not for scripts to look at.
static int isOwn(const Document *document, const Image *image) {
    const char *here = document->address, *there = image->address;
    if (image->asks || strncmp(there, "data:", 5) == 0) return 1;     // if it was asked for its server's permission, it would not be here without that
    if (!here) return 0;
    const char *end = strstr(here, "://");
    if (!end) return 0;
    size_t length = (size_t)(end - here) + 3;
    if (length == 7 && strncmp(here, "file", 4) == 0) return strncmp(there, "file://", 7) == 0;
    length += strcspn(here + length, "/?#");
    return strncmp(here, there, length) == 0 && (!there[length] || strchr("/?#", there[length]));
}

int pixelsOfNode(JSContext *context, Node *node, const uint32_t **pixels, int *width, int *height, uint32_t **owned, int *isForeign) {
    Document *document = documentOf(context);
    Image *image = node ? imageOf(document, node) : NULL;
    *owned = NULL;
    if (!image || image->state != ImageHere) return 0;
    if (image->board && image->board->gl) showGl(image->board->gl);
    if (image->canvas && !openCanvas(image)) return 0;
    *width = image->bitmap.width;
    *height = image->bitmap.height;
    *isForeign = image->canvas ? image->isForeign : !isOwn(document, image);
    if (*width < 1 || *height < 1) return 0;
    if (image->drawing) *owned = drawnPixels(image->drawing, *width, *height, *width, *height);
    else if (image->bitmap.columns != *width || image->bitmap.rows != *height) *owned = resizedPixels(&image->bitmap, *width, *height);
    *pixels = *owned ? *owned : image->bitmap.pixels;
    return *pixels != NULL;
}

void freeBoard(Image *image) {
    Board *board = image->board;
    for (int index = 0; index < board->clipCount; index++) free(board->clips[index]);
    free(board->clips);
    freeGl(board->gl);
    free(board);
    image->board = NULL;
}

// What Facet has drawn is only fetched for whoever wants it: mostly that is canvasPixels, in the size it is shown in.
void showGls(Document *document) {
    for (Image *image = document->drawings; image; image = image->next) {
        Gl *gl = image->isChanged && image->board ? image->board->gl : NULL;
        if (gl && gl->color.isOnCard) gl->isShown = 1; else if (gl) showGl(gl);
    }
}

void fetchCanvas(Image *image) { if (image->board && image->board->gl && openCanvas(image)) showGl(image->board->gl); }

const uint32_t *canvasPixels(Image *image, int width, int height) {
    Gl *gl = image->board ? image->board->gl : NULL;
    if (!gl) return NULL;
    if (gl->color.isOnCard && gl->color.width == image->bitmap.width && gl->color.height == image->bitmap.height) {
        if (image->shown && image->shownWidth == width && image->shownHeight == height) return image->shown;
        free(image->shown);
        image->shown = malloc((size_t)width * (size_t)height * 4);
        image->shownWidth = width;
        image->shownHeight = height;
        if (image->shown && showOnCard(gl, image->shown, width, height)) return image->shown;
        free(image->shown);
        image->shown = NULL;
    }
    showGl(gl);
    return NULL;
}

static void dropClips(Board *board) { // but for one, where all is seen
    while (board->clipCount) free(board->clips[--board->clipCount]);
    board->clips = growList(board->clips, 0, sizeof *board->clips);
    board->clips[board->clipCount++] = NULL;
}

void emptyBoard(Image *image) { dropClips(image->board); if (image->board->gl) sizeGl(image->board->gl); }

// The picture of a canvas that is drawn on. NULL: there is none.
static Image *boardOf(JSContext *context, int count, JSValueConst *values) {
    Node *node = count ? nodeOfValue(context, values[0]) : NULL;
    Image *image = node ? imageOf(documentOf(context), node) : NULL;
    if (!image || !image->canvas) return NULL;
    if (!image->board) { image->board = calloc(1, sizeof *image->board); if (!image->board) return NULL; dropClips(image->board); }
    return openCanvas(image) ? image : NULL;
}

ASK(openBoard) { return JS_NewBool(context, boardOf(context, count, values) != NULL); }
ASK(clearBoard) { // as when its size is said, even if it is the same
    Node *node = nodeOfValue(context, values[0]);
    if (!node || !imageOf(documentOf(context), node)) return JS_UNDEFINED;
    sizeCanvas(documentOf(context), node);
    return JS_UNDEFINED;
}

static double *numbersOf(JSContext *context, JSValueConst list, int *count) { // to be freed; NULL: it is no list
    *count = 0;
    if (!JS_IsObject(list)) return NULL;
    JSValue length = JS_GetPropertyStr(context, list, "length");
    int all = numberAt(context, 1, (JSValueConst *)&length, 0);
    JS_FreeValue(context, length);
    if (all < 0 || all > 4000000) return NULL;
    double *numbers = malloc((size_t)(all + 1) * sizeof *numbers);
    for (int index = 0; numbers && index < all; index++) { JSValue one = JS_GetPropertyUint32(context, list, (uint32_t)index); numbers[index] = realAt(context, 1, (JSValueConst *)&one, 0); JS_FreeValue(context, one); }
    if (numbers) *count = all;
    return numbers;
}

// A font is four numbers: its size, its weight, whether it is slanted, and which family.
static FontChoice fontFrom(const double *numbers, int count) {
    if (count < 4 || !(numbers[0] > 0)) return (FontChoice){ .size = 10, .weight = 400, .family = FAMILY_SYSTEM, .scale = FONT_EXACT };
    return (FontChoice){ .size = fmin(numbers[0], 4000), .weight = (int)numbers[1], .isItalic = (int)numbers[2], .family = (int)numbers[3], .scale = FONT_EXACT };
}

typedef struct { CanvasShape shape; CanvasPen pen; FontChoice font; double *path; const char *text; } Wanted;
static void endWanted(JSContext *context, Wanted *wanted) { free(wanted->path); if (wanted->text) JS_FreeCString(context, wanted->text); }

// From: a path, or [text, x, y, how much wider, ...font]; the matrix; a pen or null; whether holes are left where it crosses itself.
static int readWanted(JSContext *context, JSValueConst *values, Wanted *wanted) {
    int count;
    memset(wanted, 0, sizeof *wanted);
    JSValue first = JS_IsObject(values[0]) ? JS_GetPropertyUint32(context, values[0], 0) : JS_UNDEFINED;
    if (JS_IsString(first)) wanted->text = JS_ToCString(context, first);
    JS_FreeValue(context, first);
    wanted->path = numbersOf(context, values[0], &count);
    if (!wanted->path) { endWanted(context, wanted); return 0; }
    if (wanted->text) {
        if (count < 8) { endWanted(context, wanted); return 0; }
        wanted->font = fontFrom(wanted->path + 4, count - 4);
        wanted->shape.text = wanted->text; wanted->shape.font = &wanted->font;
        wanted->shape.x = wanted->path[1]; wanted->shape.y = wanted->path[2]; wanted->shape.stretch = wanted->path[3];
    } else { wanted->shape.path = wanted->path; wanted->shape.count = count; }
    double *numbers = numbersOf(context, values[1], &count);
    if (count >= 6) memcpy(wanted->shape.matrix, numbers, 6 * sizeof *numbers); else wanted->shape.matrix[0] = wanted->shape.matrix[3] = 1;
    free(numbers);
    numbers = numbersOf(context, values[2], &count);
    if (count >= 5) {
        wanted->pen = (CanvasPen){ .width = numbers[0], .miter = numbers[1], .end = (int)numbers[2], .join = (int)numbers[3], .dashOffset = numbers[4] };
        for (int index = 5; index < count && wanted->pen.dashCount < 32; index++) wanted->pen.dashes[wanted->pen.dashCount++] = numbers[index];
        wanted->shape.pen = &wanted->pen;
    }
    free(numbers);
    wanted->shape.isEvenOdd = JS_ToBool(context, values[3]) > 0;
    return 1;
}

// The canvas; the four of above; the paint; how strong it is; how it goes together with what is there; and the node of a picture.
ASK(drawBoard) {
    Image *image = boardOf(context, count, values);
    Wanted wanted;
    if (count < 9 || !image || !readWanted(context, values + 1, &wanted)) return JS_UNDEFINED;
    CanvasPaint *paint = calloc(1, sizeof *paint);
    const char *how = JS_ToCString(context, values[7]);
    int numberCount;
    double *numbers = numbersOf(context, values[5], &numberCount);
    Bitmap picture = { 0 }, small = { 0 };
    uint32_t *owned = NULL, *copied = NULL;
    if (paint && how && numberCount >= 14) { // kind, color, six numbers, six of a matrix; then the colors of a gradient with their places, or how a picture repeats
        int isForeign = 0, isThere = 1;
        paint->kind = (int)numbers[0];
        paint->color = (uint32_t)numbers[1];
        memcpy(paint->numbers, numbers + 2, sizeof paint->numbers);
        memcpy(paint->matrix, numbers + 8, sizeof paint->matrix);
        if (paint->kind == CanvasPicture) {
            const uint32_t *pixels = NULL;
            Node *node = nodeOfValue(context, values[8]);
            paint->repeat = numberCount > 14 ? (unsigned)numbers[14] : 0;
            paint->isPicked = numberCount > 15 && numbers[15] != 0;
            isThere = pixelsOfNode(context, node, &pixels, &picture.width, &picture.height, &owned, &isForeign);
            if (isThere) {
                picture.columns = picture.width; picture.rows = picture.height;
                picture.pixels = (uint32_t *)pixels;
                size_t bytes = (size_t)picture.width * (size_t)picture.height * sizeof *pixels;
                if (node == image->canvas) { copied = malloc(bytes); if (copied) { memcpy(copied, pixels, bytes); picture.pixels = copied; } }     // it draws itself
                double across = hypot(paint->matrix[0], paint->matrix[1]), down = hypot(paint->matrix[2], paint->matrix[3]);
                if (!paint->isPicked && (across < 0.6 || down < 0.6) && across > 0 && down > 0) { // much smaller: all of its pixels count
                    int width = (int)ceil(picture.width * fmin(1, across)), height = (int)ceil(picture.height * fmin(1, down));
                    small.pixels = resizedPixels(&picture, width, height);
                    if (small.pixels) {
                        double partX = (double)width / picture.width, partY = (double)height / picture.height;
                        small.width = small.columns = width; small.height = small.rows = height;
                        paint->matrix[0] /= partX; paint->matrix[1] /= partX; paint->matrix[2] /= partY; paint->matrix[3] /= partY;
                        paint->numbers[0] *= partX; paint->numbers[2] *= partX; paint->numbers[1] *= partY; paint->numbers[3] *= partY;
                    }
                }
                paint->picture = small.pixels ? &small : &picture;
            }
        } else for (int index = 14; index + 1 < numberCount && paint->stopCount < STOPS_ON_CANVAS; index += 2) { paint->stops[paint->stopCount].place = numbers[index]; paint->stops[paint->stopCount++].color = (uint32_t)numbers[index + 1]; }
        if (isThere) {
            drawOnCanvas(&image->bitmap, &wanted.shape, paint, realAt(context, count, values, 6), how, image->board->clips[image->board->clipCount - 1]);
            image->isForeign |= isForeign;
            touchCanvas(documentOf(context), image);
        }
    }
    free(owned); free(copied); free(small.pixels); free(numbers); free(paint);
    if (how) JS_FreeCString(context, how);
    endWanted(context, &wanted);
    return JS_UNDEFINED;
}

ASK(clipBoard) {
    Image *image = boardOf(context, count, values);
    Wanted wanted;
    if (count < 5 || !image || !readWanted(context, values + 1, &wanted)) return JS_UNDEFINED;
    uint8_t **clip = &image->board->clips[image->board->clipCount - 1], *made = clipOnCanvas(&image->bitmap, &wanted.shape, *clip);
    if (made) { free(*clip); *clip = made; }
    endWanted(context, &wanted);
    return JS_UNDEFINED;
}
ASK(keepBoard) { // the clip, or back to the one before
    Image *image = boardOf(context, count, values);
    if (!image) return JS_UNDEFINED;
    Board *board = image->board;
    if (count > 1 && JS_ToBool(context, values[1]) > 0) {
        const uint8_t *now = board->clips[board->clipCount - 1];
        size_t size = (size_t)image->bitmap.width * (size_t)image->bitmap.height;
        uint8_t *copy = now ? malloc(size + 1) : NULL;
        if (copy) memcpy(copy, now, size);
        board->clips = growList(board->clips, board->clipCount, sizeof *board->clips);
        board->clips[board->clipCount++] = copy;
    } else if (board->clipCount > 1) free(board->clips[--board->clipCount]);
    return JS_UNDEFINED;
}

ASK(measureText) { // the text and its font: how wide it is, and how far it reaches up and down: the font, and this text
    int numberCount;
    double *numbers = numbersOf(context, values[1], &numberCount), above = 0, below = 0;
    const char *text = JS_ToCString(context, values[0]);
    if (!text) { free(numbers); return JS_EXCEPTION; }
    FontChoice font = fontFrom(numbers, numberCount);
    reachOfText(&font, text, (int)strlen(text), &above, &below);
    JSValue list[] = { JS_NewFloat64(context, widthOfText(&font, 0, text, (int)strlen(text))), JS_NewFloat64(context, ascentOf(&font)), JS_NewFloat64(context, descentOf(&font)), JS_NewFloat64(context, above), JS_NewFloat64(context, below) };
    JS_FreeCString(context, text);
    free(numbers);
    return JS_NewArrayFrom(context, 5, list);
}
ASK(inkOfTextFor) { // the text and its font: left, top, right and bottom of what is drawn
    int numberCount;
    double *numbers = numbersOf(context, values[1], &numberCount), box[4] = { 0 };
    const char *text = JS_ToCString(context, values[0]);
    if (!text) { free(numbers); return JS_EXCEPTION; }
    FontChoice font = fontFrom(numbers, numberCount);
    inkOfText(&font, text, box);
    JSValue list[4];
    for (int index = 0; index < 4; index++) list[index] = JS_NewFloat64(context, box[index]);
    JS_FreeCString(context, text);
    free(numbers);
    return JS_NewArrayFrom(context, 4, list);
}
ASK(askForFontFor) { // the text and its font, as above; or nothing: is any on its way?
    Document *document = documentOf(context);
    int state = 0, numberCount;
    if (count < 2) { for (const WebFont *font = document->fonts; font; font = font->next) state |= font->state == FontWanted || font->state == FontLoading; return JS_NewInt32(context, state); }
    double *numbers = numbersOf(context, values[1], &numberCount);
    const char *text = JS_ToCString(context, values[0]);
    if (!text) { free(numbers); return JS_EXCEPTION; }
    FontChoice font = fontFrom(numbers, numberCount);
    state = askForFont(&font, text);
    if (state == 1) document->asksForFonts = 1;
    JS_FreeCString(context, text);
    free(numbers);
    return JS_NewInt32(context, state);
}
ASK(familyOf) { const char *names = JS_ToCString(context, values[0]); if (!names) return JS_EXCEPTION; int number = familyNumber(names); JS_FreeCString(context, names); return JS_NewInt32(context, number); }
ASK(colorOf) { const char *text = JS_ToCString(context, values[0]); uint32_t color = 0; if (!text) return JS_EXCEPTION; int isColor = readColor(text, &color); JS_FreeCString(context, text); return isColor ? JS_NewInt64(context, color) : JS_NewInt32(context, -1); }

static JSValue foreign(JSContext *context) { return JS_ThrowDOMException(context, "SecurityError", "Something of another site is on this canvas"); }

ASK(readBoard) { // x, y, width, height: as four bytes for each pixel
    Node *node = nodeOfValue(context, values[0]);
    const uint32_t *pixels;
    uint32_t *owned;
    int width, height, isForeign, x = numberAt(context, count, values, 1), y = numberAt(context, count, values, 2), wide = numberAt(context, count, values, 3), high = numberAt(context, count, values, 4);
    if (wide < 1 || high < 1 || (double)wide * high > 64e6) return JS_ThrowDOMException(context, "IndexSizeError", "It has no size");
    uint8_t *bytes = calloc((size_t)wide * (size_t)high, 4);
    if (!bytes) return JS_ThrowOutOfMemory(context);
    if (pixelsOfNode(context, node, &pixels, &width, &height, &owned, &isForeign)) {
        if (isForeign) { free(owned); free(bytes); return foreign(context); }
        for (int row = 0; row < high; row++) for (int column = 0; column < wide; column++) {
            int64_t fromX = (int64_t)x + column, fromY = (int64_t)y + row;
            if (fromX < 0 || fromY < 0 || fromX >= width || fromY >= height) continue;
            uint32_t color = pixels[(size_t)fromY * (size_t)width + (size_t)fromX], alpha = color >> 24;
            uint8_t *to = bytes + ((size_t)row * (size_t)wide + (size_t)column) * 4;
            for (int channel = 0; channel < 3; channel++) { uint32_t value = color >> (16 - 8 * channel) & 255; if (alpha && alpha < 255) value = (value * 255 + alpha / 2) / alpha; to[channel] = (uint8_t)(value > 255 ? 255 : value); }
            to[3] = (uint8_t)alpha;
        }
        free(owned);
    }
    JSValue made = JS_NewUint8ArrayCopy(context, bytes, (size_t)wide * (size_t)high * 4);
    free(bytes);
    return made;
}
ASK(writeBoard) { // the bytes, their width and height, where they go, and which part of them: x, y, width, height
    Image *image = boardOf(context, count, values);
    size_t length = 0;
    const uint8_t *bytes = count > 9 ? bytesOfValue(context, values[1], &length) : NULL;
    int n[8];
    if (!image || !bytes) return JS_UNDEFINED;
    for (int index = 0; index < 8; index++) n[index] = numberAt(context, count, values, index + 2);
    if (n[0] < 1 || n[1] < 1 || (double)n[0] * n[1] * 4 > (double)length) return JS_UNDEFINED;
    for (int row = 0; row < n[1]; row++) for (int column = 0; column < n[0]; column++) {
        int64_t x = (int64_t)n[2] + column, y = (int64_t)n[3] + row;
        if (column < n[4] || row < n[5] || column >= (int64_t)n[4] + n[6] || row >= (int64_t)n[5] + n[7] || x < 0 || y < 0 || x >= image->bitmap.width || y >= image->bitmap.height) continue;
        const uint8_t *from = bytes + ((size_t)row * (size_t)n[0] + (size_t)column) * 4;
        uint32_t alpha = from[3];
        image->bitmap.pixels[(size_t)y * (size_t)image->bitmap.width + (size_t)x] = alpha << 24 | (from[0] * alpha + 127) / 255 << 16 | (from[1] * alpha + 127) / 255 << 8 | (from[2] * alpha + 127) / 255;
    }
    touchCanvas(documentOf(context), image);
    return JS_UNDEFINED;
}

// MARK: - As a file

static void addBig(Buffer *buffer, uint32_t number) { uint8_t bytes[4] = { (uint8_t)(number >> 24), (uint8_t)(number >> 16), (uint8_t)(number >> 8), (uint8_t)number }; addToBuffer(buffer, bytes, 4); }
static void addChunk(Buffer *file, const char *kind, const Buffer *contents) {
    uint32_t sum = 0xFFFFFFFF;
    addBig(file, (uint32_t)contents->length);
    size_t start = file->length;
    addToBuffer(file, kind, 4);
    if (contents->length) addToBuffer(file, contents->bytes, contents->length);
    for (size_t index = start; index < file->length; index++) { sum ^= (uint8_t)file->bytes[index]; for (int bit = 0; bit < 8; bit++) sum = sum >> 1 ^ (sum & 1 ? 0xEDB88320 : 0); }
    addBig(file, ~sum);
}
ASK(pictureFile) { // PNG, whose pixels are only stored
    const uint32_t *pixels;
    uint32_t *owned, low = 1, high = 0;
    int width, height, isForeign;
    if (!pixelsOfNode(context, nodeOfValue(context, values[0]), &pixels, &width, &height, &owned, &isForeign)) return JS_NULL;
    if (isForeign) { free(owned); return foreign(context); }
    Buffer file = { 0 }, part = { 0 }, plain = { 0 };
    addToBuffer(&file, "\x89PNG\r\n\x1A\n", 8);
    addBig(&part, (uint32_t)width); addBig(&part, (uint32_t)height); addToBuffer(&part, "\x08\x06\0\0\0", 5);
    addChunk(&file, "IHDR", &part);
    reserveBuffer(&plain, ((size_t)width * 4 + 1) * (size_t)height);
    for (int y = 0; y < height; y++) {
        addToBuffer(&plain, "", 1);
        for (int x = 0; x < width; x++) {
            uint32_t color = *pixels++, alpha = color >> 24;
            uint8_t bytes[4] = { 0, 0, 0, (uint8_t)alpha };
            for (int channel = 0; channel < 3 && alpha; channel++) { uint32_t value = ((color >> (16 - 8 * channel) & 255) * 255 + alpha / 2) / alpha; bytes[channel] = (uint8_t)(value > 255 ? 255 : value); }
            addToBuffer(&plain, bytes, 4);
        }
    }
    part.length = 0;
    addToBuffer(&part, "\x78\x01", 2);
    for (size_t at = 0; at < plain.length;) {
        size_t size = plain.length - at < 65535 ? plain.length - at : 65535;
        uint8_t head[5] = { at + size == plain.length, (uint8_t)size, (uint8_t)(size >> 8), (uint8_t)~size, (uint8_t)(~size >> 8) };
        addToBuffer(&part, head, 5);
        addToBuffer(&part, plain.bytes + at, size);
        at += size;
    }
    for (size_t index = 0; index < plain.length; index++) { low = (low + (uint8_t)plain.bytes[index]) % 65521; high = (high + low) % 65521; }
    addBig(&part, high << 16 | low);
    addChunk(&file, "IDAT", &part);
    part.length = 0;
    addChunk(&file, "IEND", &part);
    JSValue made = JS_NewUint8ArrayCopy(context, (const uint8_t *)file.bytes, file.length);
    freeBuffer(&file); freeBuffer(&part); freeBuffer(&plain); free(owned);
    return made;
}
ASK(readFile) { // a picture's bytes onto a canvas, which gets its size
    Node *node = nodeOfValue(context, values[0]);
    Image *image = node ? imageOf(documentOf(context), node) : NULL;
    size_t length;
    const uint8_t *bytes = bytesOfValue(context, values[1], &length);
    Bitmap bitmap = { 0 };
    char number[16];
    if (!image || !image->canvas || !bytes || !readBitmap(bytes, length, &bitmap)) return JS_FALSE;
    uint32_t *pixels = bitmap.columns == bitmap.width && bitmap.rows == bitmap.height ? NULL : resizedPixels(&bitmap, bitmap.width, bitmap.height);
    for (int side = 0; side < 2; side++) { snprintf(number, sizeof number, "%d", side ? bitmap.height : bitmap.width); changeAttribute(documentOf(context), node, side ? "height" : "width", number); }
    if (pixels) { free(bitmap.pixels); bitmap.pixels = pixels; }
    free(image->bitmap.pixels);
    image->bitmap.pixels = bitmap.pixels;
    touchCanvas(documentOf(context), image);
    return JS_TRUE;
}

static const JSCFunctionListEntry natives[] = {
    JS_CFUNC_DEF("openBoard", 1, openBoard), JS_CFUNC_DEF("clearBoard", 1, clearBoard), JS_CFUNC_DEF("drawBoard", 9, drawBoard), JS_CFUNC_DEF("clipBoard", 5, clipBoard), JS_CFUNC_DEF("keepBoard", 2, keepBoard), JS_CFUNC_DEF("measureText", 2, measureText), JS_CFUNC_DEF("inkOfText", 2, inkOfTextFor), JS_CFUNC_DEF("askForFont", 2, askForFontFor),
    JS_CFUNC_DEF("familyOf", 1, familyOf), JS_CFUNC_DEF("colorOf", 1, colorOf), JS_CFUNC_DEF("readBoard", 5, readBoard), JS_CFUNC_DEF("writeBoard", 10, writeBoard), JS_CFUNC_DEF("pictureFile", 1, pictureFile), JS_CFUNC_DEF("readFile", 2, readFile)
};

void addBoards(JSContext *context, JSValue native) {
    JS_SetPropertyFunctionList(context, native, natives, sizeof natives / sizeof *natives);
    addGl(context, native);
}
void endBoards(JSContext *context) { JS_FreeValue(context, boardsOf(context)->kinds); boardsOf(context)->kinds = JS_UNDEFINED; }
