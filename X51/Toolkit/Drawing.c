#include "Drawing.h"
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static struct X51DrawCommand commands[X51_LONGEST_DRAW_LIST];
static struct { uint8_t target, source; } scales[X51_LONGEST_DRAW_LIST];    // of each command's surfaces
static uint32_t commandCount;
static int drawingStatus;           // of a list sent early because it was full
static Rectangle clip = { 0, 0, 32767, 32767 };

int displayScale = 1;

struct X51DisplayInformation readDisplay(void) {
    struct X51DisplayInformation display = { 0, 0, 0, 1 };
    x51ControlDisplay(X51DisplayGetInformation, (uintptr_t)&display);
    displayScale = (int)display.scale;
    display.width /= display.scale;
    display.height /= display.scale;
    return display;
}

Surface createSurfaceAt(int width, int height, int pixelBytes, int scale) {
    Surface surface = { 0, (uint32_t)(width * scale * pixelBytes), width, height, scale, NULL, NULL };
    surface.memory = x51CreateShare(surface.bytesPerRow * (uint32_t)(height * scale), X51ShareVideo, &surface.share);
    return surface;
}
Surface createSurface(int width, int height, int pixelBytes) { return createSurfaceAt(width, height, pixelBytes, displayScale); }

Surface mapSurface(uint32_t share, int width, int height, int scale) {
    Surface surface = { share, (uint32_t)(width * scale) * 4, width, height, scale, x51MapShare(share), NULL };
    return surface;
}

void releaseSurface(Surface *surface) {
    if (surface->memory) x51UnmapShare(surface->memory);
    memset(surface, 0, sizeof *surface);
}

int isEmpty(Rectangle rectangle) { return rectangle.width <= 0 || rectangle.height <= 0; }

static int smaller(int left, int right) { return left < right ? left : right; }
static int larger(int left, int right) { return left > right ? left : right; }

Rectangle intersection(Rectangle left, Rectangle right) {
    int x = larger(left.x, right.x), y = larger(left.y, right.y);
    return (Rectangle){ x, y, smaller(left.x + left.width, right.x + right.width) - x, smaller(left.y + left.height, right.y + right.height) - y };
}

Rectangle unionOf(Rectangle left, Rectangle right) {
    if (isEmpty(left)) return right;
    if (isEmpty(right)) return left;
    int x = smaller(left.x, right.x), y = smaller(left.y, right.y);
    return (Rectangle){ x, y, larger(left.x + left.width, right.x + right.width) - x, larger(left.y + left.height, right.y + right.height) - y };
}

void setClip(Rectangle newClip) { clip = newClip; }
void clearClip(void) { clip = (Rectangle){ 0, 0, 32767, 32767 }; }

static void scaleFour(int16_t *first, int scale) { for (int index = 0; index < 4; index++) first[index] = (int16_t)(first[index] * scale); }

// From points to pixels. Between surfaces of different scales a picture is stretched.
static void scaleCommands(void) {
    for (uint32_t index = 0; index < commandCount; index++) {
        struct X51DrawCommand *command = &commands[index];
        int target = scales[index].target, source = scales[index].source;
        if (target != source && (command->operation == X51DrawCopy || command->operation == X51DrawBlend)) command->operation = X51DrawScaleBlend;
        if (target != 1) {
            scaleFour(&command->destinationX, target);
            scaleFour(&command->clipX, target);
            command->cornerRadius *= (uint32_t)target;
        }
        if (source != 1) scaleFour(&command->sourceX, source);
    }
}

static void sendCommands(void) {
    scaleCommands();
    int status = commandCount ? x51Draw(commands, commandCount) : 0;
    if (status < 0) drawingStatus = status;
    commandCount = 0;
}

int finishDrawing(void) {
    sendCommands();
    int status = drawingStatus;
    drawingStatus = 0;
    return status;
}

struct X51DrawCommand *addCommand(enum X51DrawOperation operation, const Surface *target, int x, int y, int width, int height) {
    if (commandCount == X51_LONGEST_DRAW_LIST) sendCommands();
    struct X51DrawCommand *command = &commands[commandCount++];
    Rectangle visible = intersection(clip, (Rectangle){ 0, 0, target->width, target->height });
    if (isEmpty(visible)) visible.width = visible.height = 0;
    memset(command, 0, sizeof *command);
    command->operation = operation;
    command->destinationShare = target->share;
    command->destinationBytesPerRow = target->bytesPerRow;
    command->destinationX = (int16_t)x; command->destinationY = (int16_t)y;
    command->destinationWidth = (int16_t)width; command->destinationHeight = (int16_t)height;
    command->clipX = (int16_t)visible.x; command->clipY = (int16_t)visible.y;
    command->clipWidth = (int16_t)visible.width; command->clipHeight = (int16_t)visible.height;
    command->opacity = 255;
    scales[commandCount - 1].target = scales[commandCount - 1].source = (uint8_t)target->scale;
    return command;
}

struct X51DrawCommand *fill(const Surface *target, int x, int y, int width, int height, uint32_t color) {
    struct X51DrawCommand *command = addCommand(X51DrawFill, target, x, y, width, height);
    command->firstColor = color;
    return command;
}

struct X51DrawCommand *drawGradient(const Surface *target, int x, int y, int width, int height, uint32_t top, uint32_t bottom) {
    struct X51DrawCommand *command = addCommand(X51DrawGradient, target, x, y, width, height);
    command->firstColor = top;
    command->secondColor = bottom;
    return command;
}

struct X51DrawCommand *placeSurface(enum X51DrawOperation operation, const Surface *source, const Surface *target, int x, int y) {
    struct X51DrawCommand *command = addCommand(operation, target, x, y, source->width, source->height);
    if (target->scale == 2 && source->fine) source = source->fine;
    scales[commandCount - 1].source = (uint8_t)source->scale;
    command->sourceShare = source->share;
    command->sourceBytesPerRow = source->bytesPerRow;
    command->sourceWidth = (int16_t)source->width;
    command->sourceHeight = (int16_t)source->height;
    return command;
}

static void tintPixel(uint32_t *pixel, double coverage, uint32_t color) {
    uint32_t strength = coverage >= 1 ? 255 : (uint32_t)(coverage * 255), kept = 255 - (color >> 24) * strength / 255, under = bigEndian(*pixel), mixed = 0;
    for (int shift = 0; shift < 32; shift += 8) mixed |= ((color >> shift & 255) * strength / 255 + (under >> shift & 255) * kept / 255) << shift;
    *pixel = bigEndian(mixed);
}

void drawLine(const Surface *target, double fromX, double fromY, double toX, double toY, double width, uint32_t color) {
    sendCommands();
    double scale = target->scale;
    fromX *= scale; fromY *= scale; toX *= scale; toY *= scale; width *= scale;
    int lastColumn = target->width * target->scale - 1, lastRow = target->height * target->scale - 1;
    double dx = toX - fromX, dy = toY - fromY, length = dx * dx + dy * dy, reach = width / 2 + 1;
    int left = larger(0, (int)floor((fromX < toX ? fromX : toX) - reach)), right = smaller(lastColumn, (int)ceil((fromX > toX ? fromX : toX) + reach));
    int top = larger(0, (int)floor((fromY < toY ? fromY : toY) - reach)), bottom = smaller(lastRow, (int)ceil((fromY > toY ? fromY : toY) + reach));
    for (int y = top; y <= bottom; y++) {
        uint32_t *pixel = (uint32_t *)((char *)target->memory + (uint32_t)y * target->bytesPerRow) + left;
        for (int x = left; x <= right; x++, pixel++) {
            double px = x + 0.5 - fromX, py = y + 0.5 - fromY, along = length > 0 ? (px * dx + py * dy) / length : 0;
            along = along < 0 ? 0 : along > 1 ? 1 : along;
            double awayX = px - along * dx, awayY = py - along * dy, squared = awayX * awayX + awayY * awayY;
            if (squared >= reach * reach) continue;
            double coverage = width / 2 + 0.5 - sqrt(squared);
            if (coverage > 0) tintPixel(pixel, coverage, color);
        }
    }
}

void drawArc(const Surface *target, double centerX, double centerY, double radius, double fromAngle, double toAngle, double width, uint32_t color) {
    sendCommands();
    double scale = target->scale;
    centerX *= scale; centerY *= scale; radius *= scale; width *= scale;
    double startX = radius * cos(fromAngle), startY = radius * sin(fromAngle), endX = radius * cos(toAngle), endY = radius * sin(toAngle), reach = radius + width / 2 + 1;
    int left = larger(0, (int)floor(centerX - reach)), right = smaller(target->width * target->scale - 1, (int)ceil(centerX + reach));
    int top = larger(0, (int)floor(centerY - reach)), bottom = smaller(target->height * target->scale - 1, (int)ceil(centerY + reach));
    for (int y = top; y <= bottom; y++) {
        uint32_t *pixel = (uint32_t *)((char *)target->memory + (uint32_t)y * target->bytesPerRow) + left;
        for (int x = left; x <= right; x++, pixel++) {
            double px = x + 0.5 - centerX, py = y + 0.5 - centerY, angle = atan2(py, px), away;
            while (angle < fromAngle) angle += 2 * M_PI;
            if (angle <= toAngle) away = fabs(sqrt(px * px + py * py) - radius);
            else {
                double fromStart = (px - startX) * (px - startX) + (py - startY) * (py - startY), fromEnd = (px - endX) * (px - endX) + (py - endY) * (py - endY);
                away = sqrt(fromStart < fromEnd ? fromStart : fromEnd);
            }
            double coverage = width / 2 + 0.5 - away;
            if (coverage > 0) tintPixel(pixel, coverage, color);
        }
    }
}

// MARK: - Text (fonts come from X51/Tools/buildfont.c)

struct FontHeader { uint32_t identifier, cellWidth, cellHeight, firstCharacter, characterCount; };

static void measureGlyphs(Font *font) {
    int widestDigit = 0, gap = font->cellWidth > 9 ? 3 : 2;
    for (int index = 0; index < font->characterCount; index++) {
        const uint8_t *coverage = (const uint8_t *)font->glyphs.memory + index * font->cellHeight * font->cellWidth;
        int first = font->cellWidth, last = -1;
        for (int row = 0; row < font->cellHeight; row++) for (int column = 0; column < font->cellWidth; column++) {
            if (coverage[row * font->cellWidth + column] < 24) continue;
            if (column < first) first = column;
            if (column > last) last = column;
        }
        int character = font->firstCharacter + index;
        font->inkStart[character] = last < 0 ? 0 : (uint8_t)first;
        font->inkWidth[character] = last < 0 ? 0 : (uint8_t)(last - first + 1);
        font->advance[character] = (uint8_t)(last < 0 ? font->cellWidth / 2 : last - first + 1 + gap);
        if (character >= '0' && character <= '9' && font->advance[character] > widestDigit) widestDigit = font->advance[character];
    }
    for (int digit = '0'; digit <= '9'; digit++) font->advance[digit] = (uint8_t)widestDigit; // numbers that change do not move
}

// The first words of a font's or an icon's file.
static int readHeader(int descriptor, void *header, size_t byteCount) {
    if (read(descriptor, header, byteCount) != (ssize_t)byteCount) return 0;
    for (uint32_t *word = header; byteCount; word++, byteCount -= sizeof *word) *word = bigEndian(*word);
    return 1;
}

static int readFont(Font *font, const char *path, int scale) {
    struct FontHeader header;
    int descriptor = open(path, O_RDONLY), status = -X51ErrorInvalid;
    if (descriptor < 0) return -errno;
    if (readHeader(descriptor, &header, sizeof header) && header.identifier == 0x464F4E54 && header.cellWidth && header.cellWidth <= 64
        && header.cellHeight && header.cellHeight <= 128 && header.firstCharacter == 32 && header.characterCount && header.characterCount <= 95) {
        font->cellWidth = (int)header.cellWidth; font->cellHeight = (int)header.cellHeight;
        font->firstCharacter = (int)header.firstCharacter; font->characterCount = (int)header.characterCount;
        font->glyphs = createSurfaceAt(font->cellWidth / scale, font->cellHeight / scale * font->characterCount, 1, scale);
        int byteCount = font->cellWidth * font->cellHeight * font->characterCount;
        if (!font->glyphs.memory) status = -X51ErrorOutOfMemory;
        else if (read(descriptor, font->glyphs.memory, (size_t)byteCount) == byteCount) { measureGlyphs(font); status = 0; }
    }
    close(descriptor);
    return status;
}

int loadFont(Font *font, const char *path) {
    char finePath[96];
    Font *fine = calloc(1, sizeof *fine);   // stays: the glyphs in it are used
    snprintf(finePath, sizeof finePath, "%s2x", path);
    int status = readFont(font, path, 1);
    if (status < 0) return status;
    if (fine && readFont(fine, finePath, 2) == 0 && fine->cellWidth == font->cellWidth * 2 && fine->cellHeight == font->cellHeight * 2) font->glyphs.fine = &fine->glyphs;
    return 0;
}

static void drawGlyph(const Font *font, const Surface *target, int x, int y, int character, int firstColumn, int columns, uint32_t color) {
    const Surface *glyphs = &font->glyphs;
    if (target->scale == 2 && glyphs->fine) { // its ink may begin half a point outside
        glyphs = glyphs->fine;
        x -= firstColumn;
        firstColumn = 0;
        columns = font->cellWidth;
    }
    struct X51DrawCommand *command = addCommand(X51DrawTintCoverage, target, x, y, columns, font->cellHeight);
    scales[commandCount - 1].source = (uint8_t)glyphs->scale;
    command->sourceShare = glyphs->share;
    command->sourceBytesPerRow = glyphs->bytesPerRow;
    command->sourceX = (int16_t)firstColumn;
    command->sourceY = (int16_t)((character - font->firstCharacter) * font->cellHeight);
    command->firstColor = color;
}

void drawCell(const Font *font, const Surface *target, int x, int y, unsigned character, uint32_t color) {
    if (character <= ' ' || character >= (unsigned)(font->firstCharacter + font->characterCount)) return;
    drawGlyph(font, target, x, y, (int)character, 0, font->cellWidth, color);
}

static int shownCharacter(const Font *font, unsigned char character) {
    if ((character & 0xC0) == 0x80) return 0;       // the rest of a letter Meridian does not have
    return character >= font->firstCharacter && character < font->firstCharacter + font->characterCount ? character : '?';
}

int drawText(const Font *font, const Surface *target, int x, int y, const char *text, uint32_t color) {
    int start = x;
    for (; *text; text++) {
        int character = shownCharacter(font, (unsigned char)*text);
        if (!character) continue;
        int isDigit = character >= '0' && character <= '9', inset = isDigit ? (font->advance[character] - font->inkWidth[character]) / 2 : 0;
        if (font->inkWidth[character]) drawGlyph(font, target, x + inset, y, character, font->inkStart[character], font->inkWidth[character], color);
        x += font->advance[character];
    }
    return x - start;
}

int textWidth(const Font *font, const char *text) {
    int width = 0;
    for (; *text; text++) { int character = shownCharacter(font, (unsigned char)*text); if (character) width += font->advance[character]; }
    return width;
}

const char *fittedText(const Font *font, const char *text, int width) {
    static char fitted[1024];
    if (textWidth(font, text) <= width) return text;
    size_t length = 0;
    for (int used = textWidth(font, "..."); text[length] && length < sizeof fitted - 4; length++) {
        int character = shownCharacter(font, (unsigned char)text[length]);
        if (character) used += font->advance[character];
        if (used > width) break;
    }
    while (length && text[length - 1] == ' ') length--;
    memcpy(fitted, text, length);
    strcpy(fitted + length, "...");
    return fitted;
}

// MARK: - Icons

static Surface readIcon(const char *name, int scale) {
    uint32_t header[3];
    char path[96];
    Surface icon = { 0 };
    snprintf(path, sizeof path, "/System/Icons/%s%s", name, scale == 2 ? "2x" : "");
    int descriptor = open(path, O_RDONLY);
    if (descriptor < 0) return icon;
    if (readHeader(descriptor, header, sizeof header) && header[0] == 0x49434F4E && header[1] && header[1] <= 256 && header[2] && header[2] <= 256) {
        icon = createSurfaceAt((int)header[1] / scale, (int)header[2] / scale, 4, scale);
        int byteCount = (int)(header[1] * header[2] * 4);
        if (icon.memory && read(descriptor, icon.memory, (size_t)byteCount) != byteCount) releaseSurface(&icon);
    }
    close(descriptor);
    return icon;
}

Surface loadIcon(const char *name) {
    Surface icon = readIcon(name, 1), *fine = calloc(1, sizeof *fine);   // stays with the icon
    if (!icon.memory) { name = "Program"; icon = readIcon(name, 1); }
    if (fine) *fine = readIcon(name, 2);
    if (fine && fine->memory) icon.fine = fine;
    return icon;
}
