// What is behind things on a page, and how much of them is seen: backgrounds, gradients, borders,
// shadows, masks and filters.
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "Paint.h"
#if defined(__clang__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#include <arm_neon.h>
#endif

Area window, bounds;

int pixelAt(double place, int scale) {
    place = floor(place * scale + 0.5);
    return place > 1e8 ? 100000000 : place < -1e8 ? -100000000 : (int)place;
}

// MARK: - Shapes

double coverOf(const Shape *shape, double x, double y) {
    if (x <= shape->left || x >= shape->right || y <= shape->top || y >= shape->bottom) return 0;
    if (!shape->isRound) return 1;
    int isBelow = y > (shape->top + shape->bottom) / 2, isRight = x > (shape->left + shape->right) / 2;
    for (int turn = 0; turn < 4; turn++) { // the corner next to it first; a large one may reach over the middle
        int corner = (isBelow ? isRight ? 2 : 3 : isRight ? 1 : 0) ^ turn, isLow = corner > 1, isFar = corner == 1 || corner == 2;
        double across = shape->across[corner], down = shape->down[corner];
        if (across < 0.5 || down < 0.5) continue;
        double dx = isFar ? x - (shape->right - across) : shape->left + across - x, dy = isLow ? y - (shape->bottom - down) : shape->top + down - y;
        if (dx <= 0 || dy <= 0) continue;
        dx /= across; dy /= down;
        double far = sqrt(dx * dx + dy * dy), steep = sqrt(dx * dx / (across * across) + dy * dy / (down * down)), away = steep > 0 ? (far - 1) * far / steep : -1;
        return away >= 0.5 ? 0 : away <= -0.5 ? 1 : 0.5 - away;
    }
    return 1;
}

Shape shapeOf(const Style *style, double x, double y, double width, double height, int scale) {
    Shape shape = { .left = pixelAt(x, scale), .top = pixelAt(y, scale), .right = pixelAt(x + width, scale), .bottom = pixelAt(y + height, scale) };
    double less = 1, wide = shape.right - shape.left, high = shape.bottom - shape.top;
    for (int corner = 0; corner < 4; corner++) {
        shape.across[corner] = pixelsOf(style->radius[corner], width) * scale;
        shape.down[corner] = pixelsOf(style->radiusDown[corner], height) * scale;
        if (shape.across[corner] >= 0.5 && shape.down[corner] >= 0.5) shape.isRound = 1; else shape.across[corner] = shape.down[corner] = 0;
    }
    if (!shape.isRound) return shape;
    double sums[4] = { shape.across[0] + shape.across[1], shape.across[2] + shape.across[3], shape.down[0] + shape.down[3], shape.down[1] + shape.down[2] };
    for (int side = 0; side < 4; side++) { double room = side < 2 ? wide : high; if (sums[side] * less > room) less = room / sums[side]; }
    for (int corner = 0; corner < 4; corner++) { shape.across[corner] *= less; shape.down[corner] *= less; }
    return shape;
}

Shape insideShape(const Shape *shape, const double edges[4]) {
    Shape inside = *shape;
    inside.left += edges[SideLeft]; inside.right -= edges[SideRight]; inside.top += edges[SideTop]; inside.bottom -= edges[SideBottom];
    for (int corner = 0; corner < 4 && shape->isRound; corner++) {
        inside.across[corner] -= edges[corner == 0 || corner == 3 ? SideLeft : SideRight];
        inside.down[corner] -= edges[corner < 2 ? SideTop : SideBottom];
        if (inside.across[corner] <= 0 || inside.down[corner] <= 0) inside.across[corner] = inside.down[corner] = 0;
    }
    return inside;
}

static Area seenOf(const Shape *shape) {
    Area area = { (int)floor(shape->left), (int)floor(shape->top), (int)ceil(shape->right), (int)ceil(shape->bottom) };
    if (area.left < window.left) area.left = window.left;
    if (area.top < window.top) area.top = window.top;
    if (area.right > window.right) area.right = window.right;
    if (area.bottom > window.bottom) area.bottom = window.bottom;
    return area;
}

void straightPart(const Shape *shape, double y, double *from, double *to) {
    *from = shape->left; *to = shape->right;
    if (!shape->isRound) return;
    if (y < shape->top + shape->down[0] && shape->left + shape->across[0] > *from) *from = shape->left + shape->across[0];
    if (y > shape->bottom - shape->down[3] && shape->left + shape->across[3] > *from) *from = shape->left + shape->across[3];
    if (y < shape->top + shape->down[1] && shape->right - shape->across[1] < *to) *to = shape->right - shape->across[1];
    if (y > shape->bottom - shape->down[2] && shape->right - shape->across[2] < *to) *to = shape->right - shape->across[2];
}

// From one place in a row to another, all of it.
static void fillRow(uint32_t *to, int from, int until, uint32_t color) {
    uint32_t alpha = color >> 24, solid = inMemory(color);
    if (alpha == 255) { for (int place = from; place < until; place++) to[place] = solid; return; }
    // As mix does it, two bytes of a pixel at a time and in the order they have in memory:
    // (n + 1 + n / 256) / 256 is n / 255 for all there can be.
    uint32_t kept = 255 - alpha, one = (solid & 0xFF00FF) * alpha + 0x7F007F, other = (solid >> 8 & 0xFF00FF) * alpha + 0x7F007F, whole = inMemory(0xFF000000);
    for (int place = from; place < until; place++) {
        uint32_t under = to[place], low = (under & 0xFF00FF) * kept + one, high = (under >> 8 & 0xFF00FF) * kept + other;
        low = (low + 0x10001 + (low >> 8 & 0xFF00FF)) >> 8 & 0xFF00FF;
        high = (high + 0x10001 + (high >> 8 & 0xFF00FF)) & 0xFF00FF00;
        to[place] = low | high | whole;
    }
}

typedef struct { const Picture *part; Area area; uint32_t color; } PartFilling;
static void fillPartRows(void *context, int from, int until) {
    const PartFilling *all = context;
    for (int row = from; row < until; row++) fillRow(rowAt(all->part, row), all->area.left, all->area.right, all->color);
}
void fillPart(const Picture *part, Area area, uint32_t color) { doRows(fillPartRows, &(PartFilling){ part, area, 0xFF000000 | color }, area.top, area.bottom, area.right - area.left); }

typedef struct { const Picture *to, *from; Area area; } AreaCopying;
static void copyAreaRows(void *context, int from, int until) {
    const AreaCopying *all = context;
    for (int row = from; row < until; row++) memcpy(rowAt(all->to, row) + all->area.left, rowAt(all->from, row) + all->area.left, (size_t)(all->area.right - all->area.left) * 4);
}
void copyArea(const Picture *to, const Picture *from, Area area) { if (area.left < area.right) doRows(copyAreaRows, &(AreaCopying){ to, from, area }, area.top, area.bottom, area.right - area.left); }

typedef struct { const Picture *picture; const Shape *shape; const Shape *hole; Area area; uint32_t color; uint32_t alpha; } ShapeFilling;
static void fillShapeRows(void *context, int from_, int until_) {
    const ShapeFilling *all = context;
    const Picture *picture = all->picture;
    const Shape *shape = all->shape;
    const Shape *hole = all->hole;
    const Area area = all->area;
    const uint32_t color = all->color;
    const uint32_t alpha = all->alpha;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5, from, until;
        straightPart(shape, y, &from, &until);
        int first = (int)ceil(from - 0.5), last = (int)ceil(until - 0.5), empty = 0, emptyEnd = 0;      // the middles of these are inside
        if (first < area.left) first = area.left;
        if (last > area.right) last = area.right;
        if (y <= shape->top || y >= shape->bottom || last < first) last = first = area.right;
        if (hole && y > hole->top && y < hole->bottom) { // where there is nothing, and what is left and right of that
            straightPart(hole, y, &from, &until);
            empty = (int)ceil(from - 0.5); emptyEnd = (int)ceil(until - 0.5);
            if (empty < area.left) empty = area.left;
            if (emptyEnd < empty) emptyEnd = empty;
        }
        if (!hole) fillRow(to, first, last, color);
        for (int place = area.left; place < area.right; place++) {
            if (!hole && place == first && last > first) { place = last - 1; continue; }
            if (hole && place == empty && emptyEnd > empty) { place = emptyEnd - 1; continue; }
            double x = place + 0.5, cover = place >= first && place < last ? 1 : coverOf(shape, x, y);
            if (hole) cover -= coverOf(hole, x, y);
            uint32_t strength = cover >= 1 ? alpha : cover <= 0 ? 0 : (uint32_t)(cover * alpha + 0.5);
            if (strength) to[place] = inMemory(mix(inMemory(to[place]), color, strength));
        }
    }
}

void fillShape(const Picture *picture, const Shape *shape, const Shape *hole, uint32_t color) {
    Area area = seenOf(shape);
    uint32_t alpha = color >> 24;
    if (!alpha || area.left >= area.right) return;
    doRows(fillShapeRows, &(ShapeFilling){ picture, shape, hole, area, color, alpha }, area.top, area.bottom, area.right - area.left);
}

// MARK: - Gradients

#define SHADES 1024
// All shades of a gradient whose line is `length` points long, from 0 to `most` of it.
static void findShades(const Gradient *gradient, double length, uint32_t shades[SHADES], double *least, double *most) {
    double places[STOP_LIMIT];
    int count = gradient->count;
    for (int index = 0; index < count; index++) {
        const Length *place = &gradient->stops[index].place;
        places[index] = place->isAuto ? -1e9 : (length > 0 ? place->pixels / length : 0) + place->percent / 100;
    }
    if (places[0] < -1e8) places[0] = 0;
    if (places[count - 1] < -1e8) places[count - 1] = count > 1 ? 1 : 0;
    double before = places[0];
    for (int index = 1; index < count; index++) {
        if (places[index] < -1e8) { // evenly up to the next that has one
            int next = index;
            while (places[next] < -1e8) next++;
            places[index] = before + (places[next] - before) / (next - index + 1);
        }
        if (places[index] < before) places[index] = before;
        before = places[index];
    }
    *least = 0; *most = 1;
    if (gradient->isRepeated && before > places[0]) { *least = places[0]; *most = before; }
    for (int shade = 0, stop = 0; shade < SHADES; shade++) {
        double at = *least + (*most - *least) * shade / (SHADES - 1), parts[4];
        while (stop < count && places[stop] <= at) stop++;
        int right = stop < count ? stop : count - 1, left = stop > 0 ? stop - 1 : 0;
        double part = right != left && places[right] > places[left] ? (at - places[left]) / (places[right] - places[left]) : 0;
        uint32_t from = gradient->stops[left].color, to = gradient->stops[right].color, result = 0;
        double fromAlpha = (from >> 24) * (1 - part), toAlpha = (to >> 24) * part;
        parts[3] = fromAlpha + toAlpha;     // the colors count as much as they are seen
        for (int index = 0; index < 3; index++) parts[index] = parts[3] > 0 ? ((from >> index * 8 & 255) * fromAlpha + (to >> index * 8 & 255) * toAlpha) / parts[3] : 0;
        for (int index = 0; index < 4; index++) result |= (uint32_t)(parts[index] + 0.5) << index * 8;
        shades[shade] = result;
    }
}

typedef struct { const Gradient *gradient; const Shape *shape; const Picture *picture; const uint32_t *shades; Area area; double x; double y; double width; double height; unsigned repeat; uint32_t tint; int scale; int isSteady; int isSolid; double acrossX; double acrossY; double start; double least; double most; double reachX; double reachY; double centerX; double centerY; double angle; } GradientPainting;
static void paintGradientRows(void *context, int from_, int until_) {
    const GradientPainting *all = context;
    const Gradient *gradient = all->gradient;
    const Shape *shape = all->shape;
    const Picture *picture = all->picture;
    const uint32_t *shades = all->shades;
    const Area area = all->area;
    const double x = all->x;
    const double y = all->y;
    const double width = all->width;
    const double height = all->height;
    const unsigned repeat = all->repeat;
    const uint32_t tint = all->tint;
    const int scale = all->scale;
    const int isSteady = all->isSteady;
    const int isSolid = all->isSolid;
    const double acrossX = all->acrossX;
    const double acrossY = all->acrossY;
    const double start = all->start;
    const double least = all->least;
    const double most = all->most;
    const double reachX = all->reachX;
    const double reachY = all->reachY;
    const double centerX = all->centerX;
    const double centerY = all->centerY;
    const double angle = all->angle;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row), steady = 0;
        double pointY = (row + 0.5) / scale - y, from, until;
        if (repeat & 2) pointY -= floor(pointY / height) * height; else if (pointY < 0 || pointY >= height) continue;
        straightPart(shape, row + 0.5, &from, &until);
        int whole = (int)ceil(from - 0.5) + 1, wholeEnd = (int)ceil(until - 0.5) - 1;     // here only the color counts
        if (whole < area.left) whole = area.left;
        if (wholeEnd > area.right) wholeEnd = area.right;
        if (!isSolid || gradient->kind != GradientLine || gradient->isRepeated || (!isSteady && repeat & 1 && (area.left < x * scale || area.right > (x + width) * scale))) wholeEnd = whole;
        if (!(repeat & 1)) { if (whole < x * scale) whole = (int)ceil(x * scale); if (wholeEnd > (x + width) * scale) wholeEnd = (int)floor((x + width) * scale); }
        for (int place = area.left, isFirst = 1; place < area.right; place++) {
            if (place == whole && wholeEnd > whole) {
                double at = (start + ((place + 0.5) / scale - x) * acrossX + pointY * acrossY - least) / (most - least) * (SHADES - 1) + 0.5, step = acrossX / scale / (most - least) * (SHADES - 1);
                if (isSteady) { uint32_t color = inMemory(shades[at <= 0 ? 0 : at >= SHADES - 1 ? SHADES - 1 : (int)at]); for (; place < wholeEnd; place++) to[place] = color; }
                else for (int first = place; place < wholeEnd; place++) { double here = at + step * (place - first); to[place] = inMemory(shades[here <= 0 ? 0 : here >= SHADES - 1 ? SHADES - 1 : (int)here]); }
                place--;
                continue;
            }
            double pointX = (place + 0.5) / scale - x, at;
            if (repeat & 1) pointX -= floor(pointX / width) * width; else if (pointX < 0 || pointX >= width) continue;
            uint32_t color = steady;
            if (!isSteady || isFirst) {
                if (gradient->kind == GradientRound) { double dx = (pointX - centerX) / reachX, dy = (pointY - centerY) / reachY; at = sqrt(dx * dx + dy * dy); }
                else if (gradient->kind == GradientLine) at = start + pointX * acrossX + pointY * acrossY;
                else { at = (atan2(pointX - centerX, centerY - pointY) - angle) / (2 * M_PI); at -= floor(at); }
                at = (at - least) / (most - least);
                if (gradient->isRepeated) at -= floor(at);
                color = steady = shades[at <= 0 ? 0 : at >= 1 ? SHADES - 1 : (int)(at * (SHADES - 1) + 0.5)];
                isFirst = 0;
            }
            uint32_t strength = color >> 24;
            double middle = place + 0.5;
            if (middle <= from || middle >= until) strength = (uint32_t)(strength * coverOf(shape, middle, row + 0.5) + 0.5);
            if (strength) to[place] = inMemory(mix(inMemory(to[place]), tint ? tint : color, strength));
        }
    }
}

// A gradient over tiles of a size in points, the first of them at x, y. With a tint only how much is seen of it counts.
static void paintGradient(const Gradient *gradient, const Shape *shape, double x, double y, double width, double height, unsigned repeat, uint32_t tint, const Picture *picture) {
    uint32_t shades[SHADES];
    int scale = picture->scale;
    double acrossX = 0, acrossY = 0, start = 0, length = 1, least, most, reachX = 1, reachY = 1;
    double centerX = pixelsOf(gradient->center[0], width), centerY = pixelsOf(gradient->center[1], height), angle = gradient->angle * M_PI / 180;
    if (width <= 0 || height <= 0) return;
    if (gradient->kind == GradientRound) {
        double nearX = fabs(centerX), farX = fabs(width - centerX), nearY = fabs(centerY), farY = fabs(height - centerY);
        if (nearX > farX) { double swap = nearX; nearX = farX; farX = swap; }
        if (nearY > farY) { double swap = nearY; nearY = farY; farY = swap; }
        int isNear = gradient->extent == ExtentClosestSide || gradient->extent == ExtentClosestCorner, isCorner = gradient->extent == ExtentFarthestCorner || gradient->extent == ExtentClosestCorner;
        reachX = isNear ? nearX : farX; reachY = isNear ? nearY : farY;
        if (gradient->hasReach) { reachX = pixelsOf(gradient->reach[0], width); reachY = gradient->isCircle ? reachX : pixelsOf(gradient->reach[1], height); }
        else if (gradient->isCircle) reachX = reachY = isCorner ? hypot(reachX, reachY) : isNear ? fmin(reachX, reachY) : fmax(reachX, reachY);
        else if (isCorner) { reachX *= 1.41421356; reachY *= 1.41421356; }
        if (reachX < 0.01) reachX = 0.01;
        if (reachY < 0.01) reachY = 0.01;
        length = reachX;
    } else if (gradient->kind == GradientLine) {
        if (gradient->angle < 0) { // the line through the other two corners has one color
            angle = atan2(height, width);
            angle = gradient->angle == -1 ? angle : gradient->angle == -2 ? M_PI - angle : gradient->angle == -3 ? M_PI + angle : 2 * M_PI - angle;
        }
        length = fabs(width * sin(angle)) + fabs(height * cos(angle));
        acrossX = sin(angle) / length;
        acrossY = -cos(angle) / length;
        start = 0.5 - width / 2 * acrossX - height / 2 * acrossY;
    }
    findShades(gradient, length, shades, &least, &most);
    Area area = seenOf(shape);
    int isSteady = gradient->kind == GradientLine && fabs(acrossX) < 1e-9;    // each row has one color
    int isSolid = !tint;            // nothing is seen through it
    for (int shade = 0; shade < SHADES; shade++) isSolid &= shades[shade] >> 24 == 255;
    doRows(paintGradientRows, &(GradientPainting){ gradient, shape, picture, shades, area, x, y, width, height, repeat, tint, scale, isSteady, isSolid, acrossX, acrossY, start, least, most, reachX, reachY, centerX, centerY, angle }, area.top, area.bottom, (area.right - area.left) * (isSteady && isSolid ? 1 : isSolid && gradient->kind == GradientLine ? 3 : 8));
}

// MARK: - Backgrounds

typedef struct { double x, y, width, height; } Room;

// The boxes of an element, in points: with its borders, inside of them, and without its padding.
static Room roomOf(const Style *style, Room outer, enum BoxKind kind) {
    double edges[4];
    if (kind == BoxBorder || kind == BoxText) return outer;
    for (int side = 0; side < 4; side++) edges[side] = (style->borders[side].isShown ? style->borders[side].width : 0) + (kind == BoxContent ? pixelsOf(style->padding[side], outer.width) : 0);
    return (Room){ outer.x + edges[SideLeft], outer.y + edges[SideTop], outer.width - edges[SideLeft] - edges[SideRight], outer.height - edges[SideTop] - edges[SideBottom] };
}

static Shape clipFor(const Style *style, Room outer, enum BoxKind kind, int scale) {
    Shape shape = shapeOf(style, outer.x, outer.y, outer.width, outer.height, scale);
    if (kind == BoxBorder || kind == BoxText) return shape;
    Room inner = roomOf(style, outer, kind);
    double edges[4];
    edges[SideLeft] = pixelAt(inner.x, scale) - shape.left; edges[SideTop] = pixelAt(inner.y, scale) - shape.top;
    edges[SideRight] = shape.right - pixelAt(inner.x + inner.width, scale); edges[SideBottom] = shape.bottom - pixelAt(inner.y + inner.height, scale);
    return insideShape(&shape, edges);
}

// One picture or gradient. With a tint only how much is seen of it counts.
static void paintLayer(const Style *style, const Backdrop *layer, Room outer, uint32_t tint, const Picture *picture) {
    Image *image = layer->image;
    int scale = picture->scale;
    if (!layer->gradient && (!image || image->state != ImageHere)) return;
    Room room = roomOf(style, outer, layer->origin);
    if (room.width <= 0 || room.height <= 0) return;
    double own[2] = { room.width, room.height }, size[2];
    if (!layer->gradient) {
        const Drawing *drawing = image->drawing;
        sizeOfImage(image, 1, &own[0], &own[1]);
        own[0] *= style->zoom; own[1] *= style->zoom;
        if (own[0] <= 0 || own[1] <= 0) return;
        if (drawing && drawing->width < 0 && drawing->height < 0 && layer->fit == FitOwnSize && layer->size[0].isAuto && layer->size[1].isAuto) { // without a size of its own it takes all the room
            double by = drawing->ratio > 0 ? fmin(room.width / own[0], room.height / own[1]) : 0;
            own[0] = by > 0 ? own[0] * by : room.width;
            own[1] = by > 0 ? own[1] * by : room.height;
        } else if (drawing && drawing->ratio <= 0 && layer->fit != FitOwnSize) { own[0] = room.width; own[1] = room.height; }
    }
    size[0] = own[0]; size[1] = own[1];
    if (layer->fit != FitOwnSize) {
        double across = room.width / own[0], down = room.height / own[1], by = (layer->fit == FitCover) == (across > down) ? across : down;
        if (!layer->gradient) { size[0] = own[0] * by; size[1] = own[1] * by; }
    } else {
        int isWide = !layer->size[0].isAuto, isHigh = !layer->size[1].isAuto;
        if (isWide) size[0] = pixelsOf(layer->size[0], room.width);
        if (isHigh) size[1] = pixelsOf(layer->size[1], room.height);
        if (isWide && !isHigh && !layer->gradient) size[1] = size[0] * own[1] / own[0];
        if (isHigh && !isWide && !layer->gradient) size[0] = size[1] * own[0] / own[1];
    }
    double left = room.x + pixelsOf(layer->place[0], room.width - size[0]), top = room.y + pixelsOf(layer->place[1], room.height - size[1]);
    Shape shape = clipFor(style, outer, layer->clip, scale);
    if (layer->gradient) paintGradient(layer->gradient, &shape, left, top, size[0], size[1], layer->repeat, tint, picture);
    else drawImage(picture, image, pixelAt(left, scale), pixelAt(top, scale), pixelAt(size[0], scale), pixelAt(size[1], scale), &shape, layer->repeat, tint);
}

static void paintLayers(const Style *style, Room outer, const Picture *picture) {
    for (int index = style->backdrop.count - 1; index >= 0; index--) paintLayer(style, &style->backdrop.list[index], outer, 0, picture);
}

static int isForText(const Style *style) { return style->backdrop.count && style->backdrop.list[style->backdrop.count - 1].clip == BoxText; }

// Behind all of a page. The room is in points, of the part that is drawn.
void paintBackdrop(const Node *node, double x, double y, double width, double height, double scroll, const Picture *picture) {
    Style style = *node->style;
    (void)scroll;
    memset(style.radius, 0, sizeof style.radius);
    memset(style.borders, 0, sizeof style.borders);
    paintLayers(&style, (Room){ x, y, width, height }, picture);
}

// MARK: - Shadows

// How much of a bell curve is before a place.
static double exactBell(double x) {
    double size = fabs(x), t = 1 / (1 + 0.2316419 * size), tail = 0.39894228 * exp(-size * size / 2) * t * (0.31938153 + t * (-0.356563782 + t * (1.781477937 + t * (-1.821255978 + t * 1.330274429))));
    return x > 0 ? 1 - tail : tail;
}

static float knownBell[1025];           // from -4 to 4
static void prepareBell(void) { if (knownBell[1024] == 0) for (int index = 0; index < 1025; index++) knownBell[index] = (float)exactBell((index - 512) / 128.0); }      // before rows are shared out

static float bellBefore(double x) {
    double place = (x + 4) * 128;
    if (place <= 0) return 0;
    if (place >= 1024) return 1;
    int index = (int)place;
    return knownBell[index] + (knownBell[index + 1] - knownBell[index]) * (float)(place - index);
}

#define SHADOW_SAMPLES 9
#define SHADOW_ROOM 600000.0        // pixels of a shadow that is kept
#define SHADOWS_KEPT 16

// The strength of a blurred shape in a row, for `count` places from `left` on, without those from `skip` to `skipEnd`.
static void shadowRow(const Shape *shape, double softness, const double weights[SHADOW_SAMPLES], double sum, double ends[SHADOW_SAMPLES][2], int left, int count, int skip, int skipEnd, float *strengths) {
    double reach = softness * 3, shares[SHADOW_SAMPLES];
    int firsts[SHADOW_SAMPLES], runCount = 0;       // samples that end at the same places count once, with the weight of them all
    for (int sample = 0; sample < SHADOW_SAMPLES; sample++) {
        if (sample && ends[sample][0] == ends[sample - 1][0] && ends[sample][1] == ends[sample - 1][1]) { shares[runCount - 1] += weights[sample]; continue; }
        firsts[runCount] = sample;
        shares[runCount++] = weights[sample];
    }
    for (int run = 0; run < runCount; run++) shares[run] /= sum;
    for (int place = left; place < left + count; place++) {
        if (place == skip && skipEnd > skip) { place = skipEnd - 1; continue; }
        double x = place + 0.5, strength = 0;
        if (!shape->isRound) strength = bellBefore((x - shape->left) / softness) - bellBefore((x - shape->right) / softness);
        else if (x > shape->left + reach + shape->across[0] && x < shape->right - reach - shape->across[1] && ends[0][0] < x && ends[0][1] > x) strength = 1;
        else for (int run = 0; run < runCount; run++) strength += shares[run] * (bellBefore((x - ends[firsts[run]][0]) / softness) - bellBefore((x - ends[firsts[run]][1]) / softness));
        strengths[place - left] = (float)strength;
    }
}

// Each sample is a line above or below, and the curve along it is known exactly.
static void shadowEnds(const Shape *shape, double softness, double y, double ends[SHADOW_SAMPLES][2]) {
    for (int sample = 0; sample < SHADOW_SAMPLES; sample++) {
        double at = y + (sample - SHADOW_SAMPLES / 2) * 0.62 * softness, from = shape->left, until = shape->right;
        if (shape->isRound) for (int corner = 0; corner < 4; corner++) {
            double down = shape->down[corner], across = shape->across[corner], dy = corner < 2 ? shape->top + down - at : at - (shape->bottom - down);
            if (down <= 0 || dy <= 0) continue;
            double less = dy >= down ? across : across * (1 - sqrt(1 - dy * dy / (down * down)));
            if (corner == 0 || corner == 3) from = fmax(from, shape->left + less); else until = fmin(until, shape->right - less);
        }
        ends[sample][0] = from;
        ends[sample][1] = until > from ? until : from;
    }
}

// Shadows of the same size are drawn again and again: of things beside each other, and while something moves.
typedef struct { Shape shape; double softness; uint16_t *strengths; int width, height; unsigned lastUse; } KeptShadow;      // the shape from the first of its pixels; strengths NULL: it was seen once

static const KeptShadow *keptShadow(const Shape *shape, double softness, const double weights[SHADOW_SAMPLES], double sum, int left, int top) {
    static KeptShadow list[SHADOWS_KEPT];
    static unsigned uses;
    Shape own = *shape;
    own.left -= left; own.right -= left; own.top -= top; own.bottom -= top;
    int width = (int)ceil(own.right + softness * 3), height = (int)ceil(own.bottom + softness * 3);
    if ((double)width * height > SHADOW_ROOM) return NULL;
    KeptShadow *kept = &list[0];
    for (int index = 0; index < SHADOWS_KEPT; index++) {
        KeptShadow *one = &list[index];
        const Shape *other = &one->shape;
        if (one->softness == softness && other->left == own.left && other->top == own.top && other->right == own.right && other->bottom == own.bottom && other->isRound == own.isRound && memcmp(other->across, own.across, sizeof own.across) == 0 && memcmp(other->down, own.down, sizeof own.down) == 0) {
            one->lastUse = ++uses;
            if (one->strengths) return one;
            float *row = malloc((size_t)width * sizeof *row);
            uint16_t *strengths = row ? malloc((size_t)width * (size_t)height * sizeof *strengths) : NULL;
            if (strengths) for (int line = 0; line < height; line++) {
                double y = line + 0.5, ends[SHADOW_SAMPLES][2], upper = bellBefore((y - own.top) / softness) - bellBefore((y - own.bottom) / softness);
                shadowEnds(&own, softness, y, ends);
                shadowRow(&own, softness, weights, sum, ends, 0, width, width, width, row);
                for (int place = 0; place < width; place++) strengths[(size_t)line * (size_t)width + (size_t)place] = (uint16_t)(fmax(0, fmin(1, row[place] * upper)) * 65535 + 0.5);
            }
            free(row);
            one->strengths = strengths;
            one->width = width; one->height = height;
            return strengths ? one : NULL;
        }
        if (one->lastUse < kept->lastUse) kept = one;
    }
    free(kept->strengths);
    *kept = (KeptShadow){ own, softness, NULL, 0, 0, ++uses };
    return NULL;
}

// Pixels beside each other, of one color, each as strong as it says; the same as mix.
static void mixRow(uint32_t *to, const uint8_t *strengths, int count, uint32_t color) {
    int place = 0;
#if defined(__clang__) && defined(__ARM_NEON) && __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    const uint8x8_t parts[3] = { vdup_n_u8((uint8_t)(color >> 16)), vdup_n_u8((uint8_t)(color >> 8)), vdup_n_u8((uint8_t)color) };
    for (; place + 8 <= count; place += 8) {
        uint8x8_t strength = vld1_u8(strengths + place), kept = vmvn_u8(strength);
        if (!vget_lane_u64(vreinterpret_u64_u8(strength), 0)) continue;
        uint8x8x4_t under = vld4_u8((const uint8_t *)(to + place));       // alpha, red, green, blue
        under.val[0] = vdup_n_u8(255);
        for (int part = 0; part < 3; part++) {
            uint16x8_t sum = vaddq_u16(vmlal_u8(vmull_u8(parts[part], strength), under.val[part + 1], kept), vdupq_n_u16(127));
            under.val[part + 1] = vshrn_n_u16(vaddq_u16(vsraq_n_u16(sum, sum, 8), vdupq_n_u16(1)), 8);
        }
        vst4_u8((uint8_t *)(to + place), under);
    }
#endif
    for (; place < count; place++) if (strengths[place]) to[place] = inMemory(mix(inMemory(to[place]), color, strengths[place]));
}

typedef struct { const Picture *picture; const Shape *shape; const Shape *without; const Shape *within; const KeptShadow *kept; const double *weights; Area area; double softness; double sum; int keptLeft; int keptTop; uint32_t color; } ShadowPainting;
static void paintShadowRows(void *context, int from_, int until_) {
    const ShadowPainting *all = context;
    const Picture *picture = all->picture;
    const Shape *shape = all->shape;
    const Shape *without = all->without;
    const Shape *within = all->within;
    const KeptShadow *kept = all->kept;
    const double *weights = all->weights;
    const Area area = all->area;
    const double softness = all->softness;
    const double sum = all->sum;
    const int keptLeft = all->keptLeft;
    const int keptTop = all->keptTop;
    const uint32_t color = all->color;
    float *strengths = malloc((size_t)(area.right - area.left) * (sizeof *strengths + 1));
    if (!strengths) return;
    uint8_t *parts = (uint8_t *)(strengths + (area.right - area.left));
    double before[SHADOW_SAMPLES][2];
    int hasBefore = 0, knownSkip = 0, knownEnd = 0;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5, ends[SHADOW_SAMPLES][2];
        int skip = area.right, skipEnd = area.right;        // nothing is seen of it from here to there
        if (without && y > without->top && y < without->bottom) {
            double from, until;
            straightPart(without, y, &from, &until);
            skip = (int)ceil(from - 0.5); skipEnd = (int)ceil(until - 0.5);
            if (skip < area.left) skip = area.left;
            if (skipEnd > area.right) skipEnd = area.right;
            if (skipEnd <= skip) skip = skipEnd = area.right;
        }
        int isBeside = !without || y < without->top - 1 || y > without->bottom + 1;
        if (kept) {
            if (row - keptTop >= kept->height) break;
            const uint16_t *known = kept->strengths + (size_t)(row - keptTop) * (size_t)kept->width;
            int end = keptLeft + kept->width < area.right ? keptLeft + kept->width : area.right;
            uint32_t most = color >> 24;
            for (int place = area.left; place < end; place++) {
                if (place == skip && skipEnd > skip) { place = skipEnd - 1; continue; }
                uint32_t part = known[place - keptLeft] * most;
                if (!isBeside && place + 0.5 > without->left - 1 && place + 0.5 < without->right + 1) part = (uint32_t)(part * (1 - coverOf(without, place + 0.5, y)));
                part = (part + 32767) / 65535;
                if (part) to[place] = inMemory(mix(inMemory(to[place]), color, part));
            }
        } else if (softness >= 0.4) {
            shadowEnds(shape, softness, y, ends);
            double upper = bellBefore((y - shape->top) / softness) - bellBefore((y - shape->bottom) / softness);
            if (!hasBefore || memcmp(before, ends, sizeof ends) != 0 || (knownEnd > knownSkip && (skip > knownSkip || skipEnd < knownEnd))) {
                knownSkip = skip; knownEnd = skipEnd;
                shadowRow(shape, softness, weights, sum, ends, area.left, area.right - area.left, skip, skipEnd, strengths);
                memcpy(before, ends, sizeof ends);
                hasBefore = 1;
            }
            if (!within) { // but for the edges of what is above it, one row is as easy as another
                float most = (float)(upper * (color >> 24));
                int hasSkip = skipEnd > skip, ends_[2][2] = { { area.left, hasSkip ? skip : area.right }, { hasSkip ? skipEnd : area.right, area.right } };
                for (int side = 0; side < 2; side++) {
                    int first = ends_[side][0], count = ends_[side][1] - first;
                    const float *from = strengths + (first - area.left);
                    if (count <= 0) continue;
                    for (int place = 0; place < count; place++) { int part = (int)(from[place] * most + 0.5f); parts[place] = (uint8_t)(part > 255 ? 255 : part); }
                    if (!isBeside) for (int place = (int)fmax(first, floor(without->left - 1.5)), last = (int)fmin(first + count, ceil(without->right + 1.5)); place < last; place++) parts[place - first] = (uint8_t)(from[place - first] * most * (1 - coverOf(without, place + 0.5, y)) + 0.5);
                    mixRow(to + first, parts, count, color);
                }
            } else for (int place = area.left; place < area.right; place++) {
                if (place == skip && skipEnd > skip) { place = skipEnd - 1; continue; }
                double strength = strengths[place - area.left] * upper, x = place + 0.5;
                strength = (1 - strength) * coverOf(within, x, y);
                uint32_t part = (uint32_t)(strength * (color >> 24) + 0.5);
                if (part) to[place] = inMemory(mix(inMemory(to[place]), color, part > 255 ? 255 : part));
            }
        } else for (int place = area.left; place < area.right; place++) {
            if (place == skip && skipEnd > skip) { place = skipEnd - 1; continue; }
            double x = place + 0.5, strength = coverOf(shape, x, y);
            if (within) strength = (1 - strength) * coverOf(within, x, y); else if (without) strength *= 1 - coverOf(without, x, y);
            uint32_t part = (uint32_t)(strength * (color >> 24) + 0.5);
            if (part) to[place] = inMemory(mix(inMemory(to[place]), color, part));
        }
    }
    free(strengths);
}

// The shadow of a shape, only outside of `without` or, for one inside, only inside of `within`.
static void paintShadow(const Shape *shape, double softness, const Shape *without, const Shape *within, uint32_t color, const Picture *picture) {
    double reach = softness * 3, weights[SHADOW_SAMPLES], sum = 0;
    Shape larger = *shape;
    larger.left -= reach; larger.top -= reach; larger.right += reach; larger.bottom += reach;
    Area area = seenOf(within ? within : &larger);
    if (area.left >= area.right || area.top >= area.bottom) return;
    for (int sample = 0; sample < SHADOW_SAMPLES; sample++) { double far = (sample - SHADOW_SAMPLES / 2) * 0.62; sum += weights[sample] = exp(-far * far / 2); }
    prepareBell();
    int keptLeft = (int)floor(larger.left), keptTop = (int)floor(larger.top);
    const KeptShadow *kept = softness >= 0.4 && !within ? keptShadow(shape, softness, weights, sum, keptLeft, keptTop) : NULL;
    doRows(paintShadowRows, &(ShadowPainting){ picture, shape, without, within, kept, weights, area, softness, sum, keptLeft, keptTop, color }, area.top, area.bottom, (area.right - area.left) * 4);
}

static void paintShadows(const Style *style, const Shape *shape, const Shape *padding, int isInside, double scale, int isWhole, const Picture *picture) { // isWhole: also where the shape is
    const Shadow *shadows[16];
    int count = 0;
    for (const Shadow *shadow = style->shadows; shadow && count < 16; shadow = shadow->next) if (shadow->isInside == isInside) shadows[count++] = shadow;
    while (count--) { // the first is above the others
        const Shadow *shadow = shadows[count];
        Shape moved = isInside ? *padding : *shape;
        double spread = (isInside ? -shadow->spread : shadow->spread) * scale;
        moved.left += shadow->x * scale - spread; moved.right += shadow->x * scale + spread;
        moved.top += shadow->y * scale - spread; moved.bottom += shadow->y * scale + spread;
        if (moved.right < moved.left) moved.right = moved.left = (moved.left + moved.right) / 2;
        if (moved.bottom < moved.top) moved.bottom = moved.top = (moved.top + moved.bottom) / 2;
        for (int corner = 0; corner < 4; corner++) if (moved.across[corner] > 0) { moved.across[corner] = fmax(0, moved.across[corner] + spread); moved.down[corner] = fmax(0, moved.down[corner] + spread); }
        paintShadow(&moved, shadow->softness * scale / 2, isInside || isWhole ? NULL : shape, isInside ? padding : NULL, shadow->hasColor ? shadow->color : style->color, picture);
    }
}

double shadowReach(const Style *style) {
    double most = 0;
    for (const Shadow *shadow = style->shadows; shadow; shadow = shadow->next) if (!shadow->isInside) most = fmax(most, fmax(fabs(shadow->x), fabs(shadow->y)) + shadow->softness * 1.5 + fmax(0, shadow->spread));
    return most + (style->outline.isShown ? style->outline.width + fmax(0, style->outlineOffset) : 0);
}

const Node *withoutShadow;
#define SHADOW_STEP 16              // pixels that are one of a shadow, at most; what is blurred has nothing small in it

int makeOtherShadow(const Style *style, const Shape *shape, const Flat *look, Area area, const Picture *picture, OtherShadow *shadow) {
    double scale = picture->scale, least = 1e9, reach = shadowReach(style) * scale + 2, from[4] = { area.left, area.top, area.right, area.bottom };
    for (const Shadow *shadow = style->shadows; shadow; shadow = shadow->next) least = fmin(least, shadow->softness * scale / 2);
    if (!style->shadows) return 0;
    int step = least >= SHADOW_STEP * 4 ? SHADOW_STEP : least >= 8 ? (int)(least / 4) : 1;
    boundsOnFlat(look, &from[0], &from[1], &from[2], &from[3]);
    Area part = { (int)floor(fmax(from[0], shape->left - reach) / step) - 2, (int)floor(fmax(from[1], shape->top - reach) / step) - 2, (int)ceil(fmin(from[2], shape->right + reach) / step) + 2, (int)ceil(fmin(from[3], shape->bottom + reach) / step) + 2 };
    if (part.left >= part.right || part.top >= part.bottom) return 0;
    Shape small = *shape;
    small.left /= step; small.top /= step; small.right /= step; small.bottom /= step;
    for (int corner = 0; corner < 4; corner++) { small.across[corner] /= step; small.down[corner] /= step; }
    Picture parts[2] = { partOf(picture, part), partOf(picture, part) };
    int isMade = parts[0].pixels && parts[1].pixels;
    if (isMade) {
        Area bounds_ = bounds, window_ = window;
        bounds = window = part;
        for (int which = 0; which < 2; which++) {
            fillPart(&parts[which], part, which ? 0xFFFFFF : 0);
            paintShadows(style, &small, NULL, 0, scale / step, 1, &parts[which]);
        }
        filterPart(NULL, &parts[0], &parts[1], part, picture->scale);
        bounds = bounds_; window = window_;
        // It goes on under the edge, of which some pixels are only partly there.
        const double edge[4] = { 1, 1, 1, 1 };
        *shadow = (OtherShadow){ parts[0], part, step, insideShape(shape, edge) };
    }
    if (parts[1].pixels) freePart(&parts[1], part);
    if (!isMade && parts[0].pixels) freePart(&parts[0], part);
    return isMade;
}

void paintOtherShadow(const Style *style, const Shape *shape, const Flat *look, Area area, uint32_t strength, const Picture *picture) {
    OtherShadow shadow;
    if (!strength || !makeOtherShadow(style, shape, look, area, picture, &shadow)) return;
    showShadow(&shadow.picture, shadow.area, shadow.step, &shadow.shape, look, area, strength, picture);
    freePart(&shadow.picture, shadow.area);
}

// MARK: - Borders

static uint32_t edgeColor(const Style *style, const Edge *edge) { return edge->hasColor ? edge->color : style->color; }
static uint32_t withLight(uint32_t color, int isDark) { return isDark ? (color & 0xFF000000) | (color >> 1 & 0x7F7F7F) : color; }

// Whether a line with gaps is there, so far along it. Its pieces fit evenly between the corners.
static double partOfLine(const Edge *edge, double along, double length, double across, double width) {
    if (edge->line == LineDouble) { double third = floor(width / 3 + 0.5); return width < 3 || across < third || across >= width - third; }
    if (edge->line == LineDotted) {
        int count = (int)(length / (width * 2) + 0.5);
        double step = count > 0 ? (length - width) / count : length, at = fmod(along, step > 0 ? step : 1), far = hypot(at - width / 2, across - width / 2);
        if (width < 2) return at < width;
        return far > width / 2 + 0.5 ? 0 : far < width / 2 - 0.5 ? 1 : width / 2 + 0.5 - far;
    }
    if (edge->line != LineDashed) return 1;
    double dash = width * 3;
    int count = (int)((length + dash) / (dash * 2));
    double step = count > 1 ? (length - dash) / (count - 1) : length;
    return fmod(along, step > 0 ? step : 1) < dash;
}

static void paintEdges(const Style *style, const Shape *shape, const double widths[4], const Edge *edges, const Picture *picture) {
    if (widths[0] <= 0 && widths[1] <= 0 && widths[2] <= 0 && widths[3] <= 0) return;
    Shape inside = insideShape(shape, widths);
    int areAlike = 1, isPlain = 1;
    for (int side = 0; side < 4; side++) {
        if (widths[side] <= 0) { if (widths[0] > 0 || side) areAlike &= widths[side] == widths[0]; continue; }
        if (edges[side].line != LineSolid) isPlain = 0;
        if (widths[side] != widths[0] || edgeColor(style, &edges[side]) != edgeColor(style, &edges[0])) areAlike = 0;
    }
    if (areAlike && isPlain) { if (widths[0] > 0) fillShape(picture, shape, &inside, edgeColor(style, &edges[0])); return; }
    if (isPlain && !shape->isRound) { // sides that do not meet others need no look at each pixel
        int count = 0;
        for (int side = 0; side < 4; side++) count += widths[side] > 0;
        if (count == 1 || (count == 2 && (widths[SideTop] > 0) == (widths[SideBottom] > 0))) {
            for (int side = 0; side < 4; side++) if (widths[side] > 0) {
                Shape bar = *shape;
                if (side == SideTop) bar.bottom = bar.top + widths[side]; else if (side == SideBottom) bar.top = bar.bottom - widths[side]; else if (side == SideLeft) bar.right = bar.left + widths[side]; else bar.left = bar.right - widths[side];
                fillShape(picture, &bar, NULL, edgeColor(style, &edges[side]));
            }
            return;
        }
    }
    Area area = seenOf(shape);
    double wide = shape->right - shape->left, high = shape->bottom - shape->top;
    for (int row = area.top; row < area.bottom; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5;
        for (int place = area.left; place < area.right; place++) {
            double x = place + 0.5, cover = coverOf(shape, x, y);
            // Nothing is in the middle of a row, only at its ends.
            if (y > inside.top + inside.down[0] && y > inside.top + inside.down[1] && y < inside.bottom - inside.down[2] && y < inside.bottom - inside.down[3] && x > inside.left && x < inside.right - 1) { place = (int)inside.right - 1; continue; }
            if (cover > 0) cover -= coverOf(&inside, x, y);
            if (cover <= 0) continue;
            double parts[4] = { 0, 0, 0, 0 };
            double nearest = fmin(fmin(x - shape->left, shape->right - x), fmin(y - shape->top, shape->bottom - y));
            int isCorner = (x < shape->left + fmax(widths[SideLeft], shape->across[0] + shape->across[3]) || x > shape->right - fmax(widths[SideRight], shape->across[1] + shape->across[2])) && nearest < fmax(wide, high);
            for (int sample = 0; sample < (isCorner ? 4 : 1); sample++) { // corners are cut from the outer to the inner one
                double sampleX = isCorner ? place + (sample & 1 ? 0.75 : 0.25) : x, sampleY = isCorner ? row + (sample & 2 ? 0.75 : 0.25) : y, least = 1e9;
                double ways[4] = { sampleY - shape->top, shape->right - sampleX, shape->bottom - sampleY, sampleX - shape->left };
                int best = -1;
                for (int side = 0; side < 4; side++) if (widths[side] > 0 && ways[side] / widths[side] < least) { least = ways[side] / widths[side]; best = side; }
                if (best >= 0) parts[best] += isCorner ? 0.25 : 1;
            }
            double sums[4] = { 0, 0, 0, 0 };        // of blue, green, red, and how much there is
            for (int side = 0; side < 4; side++) if (parts[side] > 0) {
                const Edge *edge = &edges[side];
                int isDown = side == SideLeft || side == SideRight, isLater = side == SideRight || side == SideBottom;
                double across = side == SideTop ? y - shape->top : side == SideBottom ? shape->bottom - y : side == SideLeft ? x - shape->left : shape->right - x;
                double seen = partOfLine(edge, isDown ? y - shape->top : x - shape->left, isDown ? high : wide, across, widths[side]) * cover * parts[side];
                int isSunk = edge->line == LineInset || (edge->line == LineGroove && across < widths[side] / 2) || (edge->line == LineRidge && across >= widths[side] / 2);
                uint32_t color = edgeColor(style, edge);
                if (edge->line >= LineGroove) color = withLight(color, isSunk != isLater);
                double strength = seen * (color >> 24) / 255;
                for (int index = 0; index < 3; index++) sums[index] += (color >> index * 8 & 255) * strength;
                sums[3] += strength;
            }
            if (sums[3] < 0.002) continue;
            uint32_t color = 0, strength = (uint32_t)(fmin(1, sums[3]) * 255 + 0.5);
            for (int index = 0; index < 3; index++) color |= (uint32_t)(sums[index] / sums[3] + 0.5) << index * 8;
            to[place] = inMemory(mix(inMemory(to[place]), color, strength));
        }
    }
}

// MARK: - All of a box

static void blurBehind(const Filter *filters, const Shape *shape, const Picture *picture);

void paintBox(const Item *item, double scroll, const Picture *picture) {
    const Style *style = item->style;
    int scale = picture->scale;
    Room outer = { item->x, item->y - scroll, item->width, item->height };
    Shape shape = shapeOf(style, outer.x, outer.y, outer.width, outer.height, scale);
    double widths[4];
    if (item->isCutLeft) shape.across[0] = shape.across[3] = shape.down[0] = shape.down[3] = 0;
    if (item->isCutRight) shape.across[1] = shape.across[2] = shape.down[1] = shape.down[2] = 0;
    for (int side = 0; side < 4; side++) {
        const Edge *edge = &style->borders[side];
        int isHere = edge->isShown && edge->width > 0 && !(side == SideLeft && item->isCutLeft) && !(side == SideRight && item->isCutRight);
        widths[side] = isHere ? floor(edge->width * scale) : 0;      // as in other browsers, but never none
        if (isHere && widths[side] < 1) widths[side] = 1;
    }
    if (style->filters[1]) blurBehind(style->filters[1], &shape, picture);
    Shape padding = insideShape(&shape, widths);
    if (style->shadows && item->node != withoutShadow) paintShadows(style, &shape, &padding, 0, scale, 0, picture);
    int isText = isForText(style), hasLayers = style->backdrop.count > 0;
    if (style->background >> 24 || hasLayers) {
        if (!isText) {
            Shape clip = hasLayers ? clipFor(style, outer, style->backdrop.list[style->backdrop.count - 1].clip, scale) : shape;
            if (item->isCutLeft || item->isCutRight) clip = shape;
            fillShape(picture, &clip, NULL, style->background);
            paintLayers(style, outer, picture);
        } else { // it is only seen through the letters
            Area area = seenOf(&shape);
            Picture part = partOf(picture, area), letters = part.pixels ? partOf(picture, area) : part;
            if (part.pixels && letters.pixels) {
                Area window_ = window, bounds_ = bounds;
                copyArea(&part, picture, area);
                fillPart(&letters, area, 0);
                bounds = window = area;
                fillShape(&part, &shape, NULL, style->background);
                paintLayers(style, outer, &part);
                paintTextsIn(item->node, scroll, &letters, 0xFFFFFFFF);
                for (int row = area.top; row < area.bottom; row++) for (int place = area.left; place < area.right; place++) {
                    uint32_t strength = inMemory(rowAt(&letters, row)[place]) & 255, *to = &rowAt(picture, row)[place];
                    if (strength) *to = inMemory(mix(inMemory(*to), inMemory(rowAt(&part, row)[place]), strength));
                }
                window = window_; bounds = bounds_;
            }
            if (letters.pixels) freePart(&letters, area);
            if (part.pixels) freePart(&part, area);
        }
    }
    if (style->shadows) paintShadows(style, &shape, &padding, 1, scale, 0, picture);
    paintEdges(style, &shape, widths, style->borders, picture);
    if (style->outline.isShown && style->outline.width > 0) {
        double out = (style->outlineOffset + style->outline.width) * scale, around[4] = { -out, -out, -out, -out };
        Shape line = insideShape(&shape, around);
        Edge edges[4] = { style->outline, style->outline, style->outline, style->outline };
        double thick = fmax(1, floor(style->outline.width * scale));
        for (int corner = 0; corner < 4; corner++) if (shape.across[corner] <= 0) line.across[corner] = line.down[corner] = 0;
        paintEdges(style, &line, (double[]){ thick, thick, thick, thick }, edges, picture);
    }
}

// MARK: - Parts of a picture

Picture partOf(const Picture *picture, Area area) {
    Picture part = *picture;
    int width = area.right - area.left, height = area.bottom - area.top;
    part.pixels = NULL;
    if (width <= 0 || height <= 0) return part;
    uint32_t *pixels = malloc((size_t)width * (size_t)height * 4);
    part.bytesPerRow = (uint32_t)width * 4;
    if (pixels) part.pixels = (void *)((uintptr_t)pixels - (uintptr_t)((intptr_t)area.top * (intptr_t)part.bytesPerRow + (intptr_t)area.left * 4));
    return part;
}
void freePart(Picture *part, Area area) { free((void *)((uintptr_t)part->pixels + (uintptr_t)((intptr_t)area.top * (intptr_t)part->bytesPerRow + (intptr_t)area.left * 4))); }

// MARK: - Masks

int hasCover(const Style *style) {
    for (int index = 0; index < style->mask.count; index++) if (style->mask.list[index].gradient || style->mask.list[index].picture) return 1;
    return style->clipShape != NULL;
}

static double lineCover(const double (*points)[2], int count, int isEvenOdd, double x, double y) { // four by four samples
    int inside = 0;
    for (int sample = 0; sample < 16; sample++) {
        double atX = x - 0.375 + (sample & 3) * 0.25, atY = y - 0.375 + (sample >> 2) * 0.25;
        int turns = 0;
        for (int index = 0, last = count - 1; index < count; last = index++) {
            const double *a = points[last], *b = points[index];
            if ((a[1] <= atY) == (b[1] <= atY) || atX >= a[0] + (atY - a[1]) * (b[0] - a[0]) / (b[1] - a[1])) continue;
            turns += b[1] > a[1] ? 1 : -1;
        }
        inside += isEvenOdd ? turns & 1 : turns != 0;
    }
    return inside / 16.0;
}

typedef struct { const ClipShape *clip; const double (*points)[2]; const Shape *shape; Area area; uint8_t *cover; } ShapeCovering;
static void coverRowsByShape(void *context, int from, int until) {
    const ShapeCovering *all = context;
    const ClipShape *clip = all->clip;
    uint8_t *cover = all->cover + (size_t)(from - all->area.top) * (size_t)(all->area.right - all->area.left);
    for (int row = from; row < until; row++) for (int place = all->area.left; place < all->area.right; place++, cover++) {
        double part = clip->kind == ClipPolygon ? lineCover(all->points, clip->count, clip->isEvenOdd, place + 0.5, row + 0.5) : coverOf(all->shape, place + 0.5, row + 0.5);
        *cover = (uint8_t)(*cover * part + 0.5);
    }
}

static void coverByShape(const Style *style, Room outer, Area area, int scale, uint8_t *cover) {
    const ClipShape *clip = style->clipShape;
    Room room = roomOf(style, outer, clip->box);
    double points[CLIP_POINT_LIMIT][2];
    Shape shape = { 0 };
    if (clip->kind == ClipPolygon) for (int index = 0; index < clip->count; index++) {
        points[index][0] = (room.x + pixelsOf(clip->points[index][0], room.width)) * scale;
        points[index][1] = (room.y + pixelsOf(clip->points[index][1], room.height)) * scale;
    } else if (clip->kind == ClipInset) {
        Style round = *style;
        memcpy(round.radius, clip->radius, sizeof round.radius);
        memcpy(round.radiusDown, clip->radius, sizeof round.radiusDown);
        double left = pixelsOf(clip->inset[SideLeft], room.width), top = pixelsOf(clip->inset[SideTop], room.height);
        shape = shapeOf(&round, room.x + left, room.y + top, fmax(0, room.width - left - pixelsOf(clip->inset[SideRight], room.width)), fmax(0, room.height - top - pixelsOf(clip->inset[SideBottom], room.height)), scale);
    } else if (clip->kind == ClipRound) {
        double x = pixelsOf(clip->center[0], room.width), y = pixelsOf(clip->center[1], room.height), reach[2];
        for (int axis = 0; axis < 2; axis++) {
            double at = axis ? y : x, whole = axis ? room.height : room.width, base = clip->isCircle ? sqrt((room.width * room.width + room.height * room.height) / 2) : whole;
            reach[axis] = clip->reachKind[axis] == 0 ? pixelsOf(clip->reach[axis], base) : clip->reachKind[axis] == 1 ? fmin(fabs(at), fabs(whole - at)) : fmax(fabs(at), fabs(whole - at));
        }
        if (clip->isCircle) reach[0] = reach[1] = clip->reachKind[0] == 0 ? reach[0] : clip->reachKind[0] == 1 ? fmin(reach[0], reach[1]) : fmax(reach[0], reach[1]);
        x = (x + room.x) * scale; y = (y + room.y) * scale;
        shape = (Shape){ x - reach[0] * scale, y - reach[1] * scale, x + reach[0] * scale, y + reach[1] * scale, { 0 }, { 0 }, 1 };
        for (int corner = 0; corner < 4; corner++) { shape.across[corner] = reach[0] * scale; shape.down[corner] = reach[1] * scale; }
    }
    doRows(coverRowsByShape, &(ShapeCovering){ clip, (const double (*)[2])points, &shape, area, cover }, area.top, area.bottom, (area.right - area.left) * (clip->kind == ClipPolygon ? 16 * clip->count : 2));
}

uint8_t *coverFor(const Item *item, double scroll, const Picture *picture, Area area) {
    const Style *style = item->style;
    size_t count = (size_t)(area.right - area.left) * (size_t)(area.bottom - area.top);
    uint8_t *cover = malloc(count);
    if (!cover) return NULL;
    memset(cover, 255, count);
    Room outer = { item->x, item->y - scroll, item->width, item->height };
    if (style->clipShape) coverByShape(style, outer, area, picture->scale, cover);
    uint8_t *sum = NULL;
    Area window_ = window, bounds_ = bounds;
    bounds = window = area;
    for (int index = style->mask.count - 1; index >= 0; index--) {
        const Backdrop *layer = &style->mask.list[index];
        if (!layer->gradient && !layer->picture) continue;
        Picture part = partOf(picture, area);
        if (!part.pixels) break;
        fillPart(&part, area, 0);
        paintLayer(style, layer, outer, 0xFFFFFFFF, &part);
        int isFirst = !sum;
        if (isFirst) sum = calloc(count, 1);
        uint8_t *at = sum;
        for (int row = area.top; at && row < area.bottom; row++) for (int place = area.left; place < area.right; place++, at++) {
            unsigned one = inMemory(rowAt(&part, row)[place]) & 255, other = *at;
            if (isFirst) *at = (uint8_t)one;
            else *at = (uint8_t)(layer->joins == JoinsInside ? one * other / 255 : layer->joins == JoinsWithout ? one * (255 - other) / 255 : layer->joins == JoinsApart ? (one * (255 - other) + other * (255 - one)) / 255 : one + other * (255 - one) / 255);
        }
        freePart(&part, area);
    }
    window = window_; bounds = bounds_;
    if (sum) for (size_t index = 0; index < count; index++) cover[index] = (uint8_t)(cover[index] * sum[index] / 255);
    free(sum);
    return cover;
}

// MARK: - Filters

// Three boxes one after another are nearly a bell curve. What is outside counts as nothing.
#define PORTION(size) ((1u << 24) / (size) + 1)       // times a sum of so many bytes, its highest byte is their mean
static void blurAcross(uint8_t *row, uint8_t *copy, int width, int parts, int reach) { // parts: the bytes of a pixel
    uint32_t size = (uint32_t)reach * 2 + 1, portion = PORTION(size);
    for (int turn = 0; turn < 3; turn++) {
        memcpy(copy, row, (size_t)width * (size_t)parts);
        for (int part = 0; part < parts; part++) {
            uint32_t sum = size / 2;
            for (int index = 0; index < reach && index < width; index++) sum += copy[index * parts + part];
            for (int index = 0; index < width; index++) {
                if (index + reach < width) sum += copy[(index + reach) * parts + part];
                row[index * parts + part] = (uint8_t)(sum * portion >> 24);
                if (index >= reach) sum -= copy[(index - reach) * parts + part];
            }
        }
    }
}

static void blurDown(uint8_t *pixels, uint8_t *copy, uint32_t *sums, int width, int parts, int count, int height, int reach) { // `count` columns, row by row, as memory is read
    uint32_t size = (uint32_t)reach * 2 + 1, portion = PORTION(size);
    size_t rowSize = (size_t)width * (size_t)parts, partSize = (size_t)count * (size_t)parts;
    for (int turn = 0; turn < 3; turn++) {
        for (int row = 0; row < height; row++) memcpy(copy + (size_t)row * rowSize, pixels + (size_t)row * rowSize, partSize);
        for (size_t index = 0; index < partSize; index++) sums[index] = size / 2;
        for (int row = 0; row < reach && row < height; row++) { const uint8_t *from = copy + (size_t)row * rowSize; for (size_t index = 0; index < partSize; index++) sums[index] += from[index]; }
        for (int row = 0; row < height; row++) {
            uint8_t *to = pixels + (size_t)row * rowSize;
            if (row + reach < height) { const uint8_t *from = copy + (size_t)(row + reach) * rowSize; for (size_t index = 0; index < partSize; index++) sums[index] += from[index]; }
            for (size_t index = 0; index < partSize; index++) to[index] = (uint8_t)(sums[index] * portion >> 24);
            if (row >= reach) { const uint8_t *from = copy + (size_t)(row - reach) * rowSize; for (size_t index = 0; index < partSize; index++) sums[index] -= from[index]; }
        }
    }
}

typedef struct { uint8_t *pixels, *copy; uint32_t *sums; int width, parts, height, reach; } Blurring;
static void blurSomeRows(void *context, int from, int until) {
    const Blurring *all = context;
    for (int row = from; row < until; row++) { size_t start = (size_t)row * (size_t)all->width * (size_t)all->parts; blurAcross(all->pixels + start, all->copy + start, all->width, all->parts, all->reach); }
}
static void blurSomeColumns(void *context, int from, int until) {
    const Blurring *all = context;
    blurDown(all->pixels + from * all->parts, all->copy + from * all->parts, all->sums + from * all->parts, all->width, all->parts, until - from, all->height, all->reach);
}

static void blurAll(void *pixels, int width, int parts, int height, double softness) {
    int reach = (int)((sqrt(4 * softness * softness + 1) - 1) / 2 + 0.5);
    if (reach < 1) return;
    uint8_t *copy = malloc((size_t)width * (size_t)height * (size_t)parts);
    uint32_t *sums = malloc((size_t)width * (size_t)parts * sizeof *sums);
    if (copy && sums) {
        Blurring all = { pixels, copy, sums, width, parts, height, reach };
        doRows(blurSomeRows, &all, 0, height, width * parts * 2);
        doRows(blurSomeColumns, &all, 0, width, height * parts * 2);
    }
    free(copy);
    free(sums);
}

// A strong blur leaves nothing small, so it is made of a smaller picture and that is stretched again.
// How many pixels one of the smaller is of, across and down.
static int lessFor(double softness) { int less = 1; while (less < 16 && softness / (less * 2) >= 3) less *= 2; return less; }

typedef struct { uint32_t *pixels; int columns, rows, less; } Small;

typedef struct { const uint32_t *pixels; size_t rowPixels; int width; int height; int less; Small small; int *hasFailed; } Shrinking;
static void shrinkRows(void *context, int from_, int until_) {
    const Shrinking *all = context;
    const uint32_t *pixels = all->pixels;
    const size_t rowPixels = all->rowPixels;
    const int width = all->width;
    const int height = all->height;
    const int less = all->less;
    const Small small = all->small;
    int *hasFailed = all->hasFailed;
    uint16_t *sums = malloc((size_t)width * 4 * sizeof *sums);      // of the rows that become one
    if (!sums) { *hasFailed = 1; return; }
    for (int row = from_; row < until_; row++) {
        int bottom = (row + 1) * less < height ? (row + 1) * less : height;
        size_t bytes = (size_t)width * 4;
        memset(sums, 0, bytes * sizeof *sums);
        for (int y = row * less; y < bottom; y++) { const uint8_t *from = (const uint8_t *)(pixels + (size_t)y * rowPixels); for (size_t index = 0; index < bytes; index++) sums[index] = (uint16_t)(sums[index] + from[index]); }
        uint8_t *to = (uint8_t *)(small.pixels + (size_t)row * (size_t)small.columns);
        for (int column = 0; column < small.columns; column++) {
            int right = (column + 1) * less < width ? (column + 1) * less : width;
            uint32_t all[4] = { 0, 0, 0, 0 }, count = (uint32_t)(right - column * less) * (uint32_t)(bottom - row * less);
            for (int x = column * less; x < right; x++) for (int part = 0; part < 4; part++) all[part] += sums[x * 4 + part];
            for (int part = 0; part < 4; part++) to[column * 4 + part] = (uint8_t)((all[part] + count / 2) / count);
        }
    }
    free(sums);
}

// The blurred part of a picture; `rowPixels`: from one row to the next. pixels NULL: no memory.
static Small smallBlur(const uint32_t *pixels, size_t rowPixels, int width, int height, double softness, int less) {
    Small small = { NULL, (width + less - 1) / less, (height + less - 1) / less, less };
    int failed = 0, *hasFailed = &failed;
    small.pixels = malloc((size_t)small.columns * (size_t)small.rows * 4);
    if (small.pixels) doRows(shrinkRows, &(Shrinking){ pixels, rowPixels, width, height, less, small, hasFailed }, 0, small.rows, width * less);
    if (failed) { free(small.pixels); small.pixels = NULL; }
    if (small.pixels) blurAll(small.pixels, small.columns, 4, small.rows, sqrt(softness * softness - less * less / 4.0) / less);
    return small;
}

// Rows of it as large as before, one after another. Those of the smaller picture are made wider once, 256 times as much.
typedef struct { const Small *small; int left, width, known[2]; uint16_t *wide[2]; } Stretch;

static int beginStretch(Stretch *stretch, const Small *small, int left, int width) {
    *stretch = (Stretch){ small, left, width, { -1, -1 }, { malloc((size_t)width * 8), malloc((size_t)width * 8) } };
    return stretch->wide[0] && stretch->wide[1];
}
static void endStretch(Stretch *stretch) { free(stretch->wide[0]); free(stretch->wide[1]); }

static const uint16_t *wideRow(Stretch *stretch, int row) {
    const Small *small = stretch->small;
    uint16_t *to = stretch->wide[row & 1];
    if (stretch->known[row & 1] == row) return to;
    stretch->known[row & 1] = row;
    const uint8_t *from = (const uint8_t *)(small->pixels + (size_t)row * (size_t)small->columns);
    for (int x = 0; x < stretch->width; x++) {
        int along = (2 * (x + stretch->left) + 1 - small->less) * 128 / small->less, left = along < 0 ? 0 : along >> 8, across = along < 0 ? 0 : along & 255, right = left + 1 < small->columns ? left + 1 : left;
        for (int part = 0; part < 4; part++) to[x * 4 + part] = (uint16_t)(from[left * 4 + part] * (256 - across) + from[right * 4 + part] * across);
    }
    return to;
}

static void mixRows(uint8_t *restrict to, const uint16_t *restrict one, const uint16_t *restrict other, uint32_t down, size_t count) {
    for (size_t index = 0; index < count; index++) to[index] = (uint8_t)((one[index] * (256 - down) + other[index] * down + 32768) >> 16);
}

static void stretchRow(Stretch *stretch, int y, uint32_t *to) {
    int less = stretch->small->less, at = (2 * y + 1 - less) * 128 / less, upper = at < 0 ? 0 : at >> 8, down = at < 0 ? 0 : at & 255, lower = upper + 1 < stretch->small->rows ? upper + 1 : upper;
    const uint16_t *one = wideRow(stretch, upper), *other = wideRow(stretch, lower);
    mixRows((uint8_t *)to, one, other, (uint32_t)down, (size_t)stretch->width * 4);
}

typedef struct { const Small *small; uint32_t *pixels; int width; } Stretching;
static void stretchRows(void *context, int from, int until) {
    const Stretching *all = context;
    Stretch stretch;
    if (beginStretch(&stretch, all->small, 0, all->width)) for (int y = from; y < until; y++) stretchRow(&stretch, y, all->pixels + (size_t)y * (size_t)all->width);
    endStretch(&stretch);
}

static void blur(uint32_t *pixels, int width, int height, double softness) {
    int less = lessFor(softness);
    Small small = { NULL, 0, 0, 1 };
    if (less > 1) small = smallBlur(pixels, (size_t)width, width, height, softness, less);
    if (!small.pixels) { blurAll(pixels, width, 4, height, softness); return; }
    doRows(stretchRows, &(Stretching){ &small, pixels, width }, 0, height, width * 4);
    free(small.pixels);
}

// How strong the shadow of a text is, from how strong its letters are: the same as what filterPart gives with a blur. Texts are drawn again
// for every picture, and in each twice, so the last ones are kept. NULL: it has to be done the other way.
#define SOFT_TEXTS 12
#define SOFT_ROOM 1000000               // pixels
const uint8_t *softText(const uint8_t *letters, int width, int height, double softness) {
    static struct { uint8_t *letters, *soft; int width, height; double softness; unsigned lastUse; } list[SOFT_TEXTS], *own = list;
    static unsigned uses;
    size_t count = (size_t)width * (size_t)height;
    if (lessFor(softness) > 1 || count > SOFT_ROOM) return NULL;
    for (int index = 0; index < SOFT_TEXTS; index++) if (list[index].letters && list[index].width == width && list[index].height == height && list[index].softness == softness && memcmp(list[index].letters, letters, count) == 0) { list[index].lastUse = ++uses; return list[index].soft; }
    own = list;
    for (int index = 1; index < SOFT_TEXTS; index++) if (list[index].lastUse < own->lastUse) own = &list[index];
    free(own->letters);
    own->letters = malloc(count * 2);
    own->lastUse = ++uses;
    if (!own->letters) return NULL;
    own->soft = own->letters + count;
    own->width = width; own->height = height; own->softness = softness;
    memcpy(own->letters, letters, count);
    memcpy(own->soft, letters, count);
    blurAll(own->soft, width, 1, height, softness);
    return own->soft;
}

static uint32_t changedColor(uint32_t color, const Filter *filter) { // premultiplied
    double alpha = color >> 24, parts[3], amount = filter->amount, less = fmin(1, amount);
    if (alpha <= 0) return color;
    for (int index = 0; index < 3; index++) parts[index] = (color >> index * 8 & 255) / alpha;     // blue, green, red
    double gray = parts[2] * 0.2126 + parts[1] * 0.7152 + parts[0] * 0.0722, old[3] = { parts[0], parts[1], parts[2] };
    double turn = filter->kind == FilterTurn ? amount * M_PI / 180 : 0, across = turn ? cos(turn) : 1, down = turn ? sin(turn) : 0;
    for (int index = 0; index < 3; index++) switch (filter->kind) {
    case FilterBrightness: parts[index] *= amount; break;
    case FilterContrast: parts[index] = (parts[index] - 0.5) * amount + 0.5; break;
    case FilterGray: parts[index] += (gray - parts[index]) * less; break;
    case FilterInvert: parts[index] += (1 - 2 * parts[index]) * less; break;
    case FilterSaturate: parts[index] = gray + (parts[index] - gray) * amount; break;
    case FilterSepia: { static const double old_[3][3] = { { 0.131, 0.534, 0.272 }, { 0.168, 0.686, 0.349 }, { 0.189, 0.769, 0.393 } }; parts[index] += (old[0] * old_[index][0] + old[1] * old_[index][1] + old[2] * old_[index][2] - parts[index]) * less; break; }
    default: break;
    }
    if (filter->kind == FilterTurn) {
        double red = old[2], green = old[1], blue = old[0];
        parts[2] = red * (0.213 + across * 0.787 - down * 0.213) + green * (0.715 - across * 0.715 - down * 0.715) + blue * (0.072 - across * 0.072 + down * 0.928);
        parts[1] = red * (0.213 - across * 0.213 + down * 0.143) + green * (0.715 + across * 0.285 + down * 0.140) + blue * (0.072 - across * 0.072 - down * 0.283);
        parts[0] = red * (0.213 - across * 0.213 - down * 0.787) + green * (0.715 - across * 0.715 + down * 0.715) + blue * (0.072 + across * 0.928 + down * 0.072);
    }
    if (filter->kind == FilterOpacity) alpha *= less;
    uint32_t result = (uint32_t)(alpha + 0.5) << 24;
    for (int index = 0; index < 3; index++) result |= (uint32_t)(fmax(0, fmin(1, parts[index])) * alpha + 0.5) << index * 8;
    return result;
}

double filterReach(const Filter *filters) {
    double reach = 0;
    for (const Filter *filter = filters; filter; filter = filter->next) reach += filter->kind == FilterBlur ? filter->amount * 3 : filter->kind == FilterShadow ? filter->amount * 3 + fmax(fabs(filter->x), fabs(filter->y)) : 0;
    return reach;
}

static uint32_t above(uint32_t color, uint32_t under) { // both premultiplied
    uint32_t kept = 255 - (color >> 24), result = 0;
    for (int shift = 0; shift < 32; shift += 8) { uint32_t part = (color >> shift & 255) + ((under >> shift & 255) * kept + 127) / 255; result |= (part > 255 ? 255 : part) << shift; }
    return result;
}

typedef struct { uint32_t *pixels, *shadow; int width, height, right, down; const Filter *filter; } Filtering;
static void changeRows(void *context, int from, int until) {
    const Filtering *all = context;
    for (uint32_t *at = all->pixels + (size_t)from * (size_t)all->width, *end = all->pixels + (size_t)until * (size_t)all->width; at < end; at++) if (*at >> 24) *at = changedColor(*at, all->filter);
}
static void shadeRows(void *context, int from, int until) { // its shape in the shadow's color
    const Filtering *all = context;
    const Filter *filter = all->filter;
    int width = all->width;
    for (int row = from; row < until; row++) for (int column = 0; column < width; column++) {
        int fromX = column - all->right, fromY = row - all->down;
        if (fromX < 0 || fromX >= width || fromY < 0 || fromY >= all->height) continue;
        uint32_t alpha = (all->pixels[(size_t)fromY * (size_t)width + (size_t)fromX] >> 24) * (filter->color >> 24) / 255, color = alpha << 24;
        for (int shift = 0; shift < 24; shift += 8) color |= (filter->color >> shift & 255) * alpha / 255 << shift;
        all->shadow[(size_t)row * (size_t)width + (size_t)column] = color;
    }
}
static void aboveRows(void *context, int from, int until) {
    const Filtering *all = context;
    for (size_t index = (size_t)from * (size_t)all->width; index < (size_t)until * (size_t)all->width; index++) all->pixels[index] = above(all->pixels[index], all->shadow[index]);
}

static void applyFilters(const Filter *filters, uint32_t *pixels, int width, int height, int scale) {
    size_t count = (size_t)width * (size_t)height;
    for (const Filter *filter = filters; filter; filter = filter->next) {
        if (filter->kind == FilterBlur) blur(pixels, width, height, filter->amount * scale);
        else if (filter->kind == FilterShadow) {
            uint32_t *shadow = calloc(count, 4);
            int right = pixelAt(filter->x, scale), down = pixelAt(filter->y, scale);
            if (!shadow) return;
            Filtering all = { pixels, shadow, width, height, right, down, filter };
            doRows(shadeRows, &all, 0, height, width * 2);
            blur(shadow, width, height, filter->amount * scale);
            doRows(aboveRows, &all, 0, height, width * 4);
            free(shadow);
        } else doRows(changeRows, &(Filtering){ .pixels = pixels, .width = width, .filter = filter }, 0, height, width * 16);
    }
}

typedef struct { Picture *black; const Picture *white; Area area; } AlphaFinding;
static void findAlphaRows(void *context, int from_, int until_) {
    const AlphaFinding *all = context;
    Picture *black = all->black;
    const Picture *white = all->white;
    const Area area = all->area;
    for (int row = from_; row < until_; row++) for (int place = area.left; place < area.right; place++) {
        uint32_t *at = &rowAt(black, row)[place], dark = inMemory(*at), light = white ? inMemory(rowAt(white, row)[place]) : 0xFFFFFF, alpha = 255 - ((light >> 8 & 255) - (dark >> 8 & 255));
        *at = (dark & 0xFFFFFF) | (alpha & 255) << 24;
    }
}

// Without `white` only as a pattern of light, whose lowest byte says how much there is.
void filterPart(const Filter *filters, Picture *black, const Picture *white, Area area, int scale) {
    int width = area.right - area.left, height = area.bottom - area.top;
    doRows(findAlphaRows, &(AlphaFinding){ black, white, area }, area.top, area.bottom, (area.right - area.left) * 2);
    if (filters) applyFilters(filters, rowAt(black, area.top) + area.left, width, height, scale);
}

typedef struct { const Small *small; const Picture *picture; const Shape *shape; Area area; Area more; } BlurShowing;
static void showBlurRows(void *context, int from_, int until_) {
    const BlurShowing *all = context;
    const Small *small = all->small;
    const Picture *picture = all->picture;
    const Shape *shape = all->shape;
    const Area area = all->area;
    const Area more = all->more;
    Stretch stretch;
    uint32_t *line = malloc((size_t)(area.right - area.left) * 4);
    int isReady = beginStretch(&stretch, small, area.left - more.left, area.right - area.left) && line;
    if (!isReady) until_ = from_;
    for (int row = from_; row < until_; row++) {
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5, from, until;
        straightPart(shape, y, &from, &until);
        int first = (int)ceil(from - 0.5), last = (int)ceil(until - 0.5);
        if (first < area.left) first = area.left;
        if (last > area.right) last = area.right;
        if (last < first) last = first = area.right;
        stretchRow(&stretch, row - more.top, line);
        memcpy(to + first, line + (first - area.left), (size_t)(last - first) * 4);
        for (int place = area.left; place < area.right; place++) {
            if (place == first && last > first) { place = last - 1; continue; }
            uint32_t strength = (uint32_t)(coverOf(shape, place + 0.5, y) * 255 + 0.5);
            if (strength) to[place] = inMemory(mix(inMemory(to[place]), inMemory(line[place - area.left]), strength));
        }
    }
    endStretch(&stretch);
    free(line);
}

// Only a strong blur, which most are: from the picture to the picture. 0: it is not that, or there is no memory.
static int blurStraight(const Filter *filters, const Shape *shape, Area area, Area more, const Picture *picture) {
    double softness = filters->amount * picture->scale;
    int less = lessFor(softness);
    if (filters->kind != FilterBlur || filters->next || less == 1 || picture->bytesPerRow % 4) return 0;
    Small small = smallBlur(rowAt(picture, more.top) + more.left, picture->bytesPerRow / 4, more.right - more.left, more.bottom - more.top, softness, less);
    if (!small.pixels) return 0;
    // At the edges of the picture there is less than all.
    uint8_t *at = (uint8_t *)small.pixels;
    for (int index = 0; index < small.columns * small.rows; index++, at += 4) for (int part = 1; at[0] && at[0] < 255 && part < 4; part++) { int full = (at[part] * 255 + at[0] / 2) / at[0]; at[part] = (uint8_t)(full > 255 ? 255 : full); }
    for (int index = 0; index < small.columns * small.rows; index++) *(uint8_t *)&small.pixels[index] = 255;
    int width = area.right - area.left;
    doRows(showBlurRows, &(BlurShowing){ &small, picture, shape, area, more }, area.top, area.bottom, width * 5);
    free(small.pixels);
    return 1;
}

typedef struct { const Picture *part; const Picture *picture; const Shape *shape; Area area; } FilteredShowing;
static void showFilteredRows(void *context, int from_, int until_) {
    const FilteredShowing *all = context;
    const Picture *part = all->part;
    const Picture *picture = all->picture;
    const Shape *shape = all->shape;
    const Area area = all->area;
    for (int row = from_; row < until_; row++) {
        const uint32_t *from = rowAt(part, row);
        uint32_t *to = rowAt(picture, row);
        double y = row + 0.5, whole, until;
        straightPart(shape, y, &whole, &until);
        for (int place = area.left; place < area.right; place++) {
            uint32_t color = from[place], alpha = color >> 24;      // less than all at the edges of the picture
            for (int shift = 0; alpha && alpha < 255 && shift < 24; shift += 8) { uint32_t full = (color >> shift & 255) * 255 / alpha; color = (color & ~(255u << shift)) | (full > 255 ? 255 : full) << shift; }
            if (!alpha) continue;
            if (place + 0.5 > whole && place + 0.5 < until) { to[place] = inMemory(color | 0xFF000000); continue; }
            uint32_t strength = (uint32_t)(coverOf(shape, place + 0.5, y) * 255 + 0.5);
            if (strength) to[place] = inMemory(mix(inMemory(to[place]), color, strength));
        }
    }
}

// What is behind an element that has backdrop-filter.
static void blurBehind(const Filter *filters, const Shape *shape, const Picture *picture) {
    Area area = seenOf(shape), more = area;
    int reach = pixelAt(filterReach(filters), picture->scale);
    more.left = more.left - reach < bounds.left ? bounds.left : more.left - reach; more.top = more.top - reach < bounds.top ? bounds.top : more.top - reach;
    more.right = more.right + reach > bounds.right ? bounds.right : more.right + reach; more.bottom = more.bottom + reach > bounds.bottom ? bounds.bottom : more.bottom + reach;
    if (area.left >= area.right || area.top >= area.bottom) return;
    // One color everywhere stays as it is, however much it is blurred.
    int isOne = 1;
    uint32_t first = rowAt(picture, more.top)[more.left];
    for (const Filter *filter = filters; filter; filter = filter->next) isOne &= filter->kind == FilterBlur;
    for (int row = more.top; isOne && row < more.bottom; row++) { const uint32_t *from = rowAt(picture, row); for (int place = more.left; place < more.right; place++) if (from[place] != first) { isOne = 0; break; } }
    if (isOne) return;
    if (blurStraight(filters, shape, area, more, picture)) return;
    Picture part = partOf(picture, more);
    if (!part.pixels) return;
    for (int row = more.top; row < more.bottom; row++) for (int place = more.left; place < more.right; place++) rowAt(&part, row)[place] = inMemory(rowAt(picture, row)[place]);
    applyFilters(filters, rowAt(&part, more.top) + more.left, more.right - more.left, more.bottom - more.top, picture->scale);
    doRows(showFilteredRows, &(FilteredShowing){ &part, picture, shape, area }, area.top, area.bottom, (area.right - area.left) * 2);
    freePart(&part, more);
}
