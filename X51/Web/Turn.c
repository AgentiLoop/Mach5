// transform: what is moved, turned, made larger or tilted, as a list of steps and then as a map from
// the plane a thing is laid out in to the one it is seen in.
#include <math.h>
#include <string.h>
#include "Web.h"

typedef struct { double v[4][4]; } Space;

static Space unmovedSpace(void) { Space space = { { { 1, 0, 0, 0 }, { 0, 1, 0, 0 }, { 0, 0, 1, 0 }, { 0, 0, 0, 1 } } }; return space; }

static Space joinedSpace(const Space *outer, const Space *inner) {
    Space space;
    for (int row = 0; row < 4; row++) for (int column = 0; column < 4; column++) {
        double sum = 0;
        for (int part = 0; part < 4; part++) sum += outer->v[row][part] * inner->v[part][column];
        space.v[row][column] = sum;
    }
    return space;
}

static Space movedSpace(double x, double y, double z) { Space space = unmovedSpace(); space.v[0][3] = x; space.v[1][3] = y; space.v[2][3] = z; return space; }

static Space spaceOfStep(const TurnStep *step, double width, double height) {
    Space space = unmovedSpace();
    const double *n = step->numbers;
    switch (step->kind) {
    case StepMove: return movedSpace(pixelsOf(step->move[0], width), pixelsOf(step->move[1], height), n[0]);
    case StepScale: space.v[0][0] = n[0]; space.v[1][1] = n[1]; space.v[2][2] = n[2]; break;
    case StepRotate: { // about any axis
        double long_ = sqrt(n[0] * n[0] + n[1] * n[1] + n[2] * n[2]), angle = n[3] * M_PI / 180, c = cos(angle), s = sin(angle);
        if (long_ <= 0) break;
        double x = n[0] / long_, y = n[1] / long_, z = n[2] / long_, t = 1 - c;
        double rows[3][3] = { { t * x * x + c, t * x * y - s * z, t * x * z + s * y }, { t * x * y + s * z, t * y * y + c, t * y * z - s * x }, { t * x * z - s * y, t * y * z + s * x, t * z * z + c } };
        for (int row = 0; row < 3; row++) for (int column = 0; column < 3; column++) space.v[row][column] = rows[row][column];
        break;
    }
    case StepSkew: space.v[0][1] = tan(n[0] * M_PI / 180); space.v[1][0] = tan(n[1] * M_PI / 180); break;
    case StepPerspective: if (n[0] > 0) space.v[3][2] = -1 / n[0]; break;
    case StepMatrix: for (int row = 0; row < 4; row++) for (int column = 0; column < 4; column++) space.v[row][column] = n[column * 4 + row]; break;
    }
    return space;
}

static int doesNothing(const TurnStep *step) {
    const double *n = step->numbers;
    if (step->kind == StepScale) return n[0] == 1 && n[1] == 1;
    if (step->kind == StepRotate) return fmod(n[3], 360) == 0;
    if (step->kind == StepSkew) return n[0] == 0 && n[1] == 0;
    return step->kind == StepPerspective;       // alone
}

// What is only moved keeps its shape, and needs no map.
void settleMoves(Style *style) {
    const TurnSteps *steps = style->moves;
    style->shift[0] = style->shift[1] = (Length){ 0, 0, 0 };
    style->isTurned = 0;
    for (int index = 0; steps && index < steps->count; index++) {
        const TurnStep *step = &steps->steps[index];
        if (step->kind != StepMove) { if (!doesNothing(step)) style->isTurned = 1; continue; }
        for (int axis = 0; axis < 2; axis++) { style->shift[axis].pixels += step->move[axis].pixels; style->shift[axis].percent += step->move[axis].percent; }
    }
    if (style->isTurned) style->shift[0] = style->shift[1] = (Length){ 0, 0, 0 };
}

Flat joinedFlat(const Flat *outer, const Flat *inner) {
    Flat flat;
    for (int row = 0; row < 3; row++) for (int column = 0; column < 3; column++) flat.v[row * 3 + column] = outer->v[row * 3] * inner->v[column] + outer->v[row * 3 + 1] * inner->v[3 + column] + outer->v[row * 3 + 2] * inner->v[6 + column];
    return flat;
}

int turnedBack(const Flat *flat, Flat *back) { // 0: it is seen from its edge, so not at all
    const double *m = flat->v;
    double whole = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) + m[2] * (m[3] * m[7] - m[4] * m[6]);
    if (!(fabs(whole) > 1e-9) || !(fabs(whole) < 1e12)) return 0;
    double part = 1 / whole;
    *back = (Flat){ { (m[4] * m[8] - m[5] * m[7]) * part, (m[2] * m[7] - m[1] * m[8]) * part, (m[1] * m[5] - m[2] * m[4]) * part,
                      (m[5] * m[6] - m[3] * m[8]) * part, (m[0] * m[8] - m[2] * m[6]) * part, (m[2] * m[3] - m[0] * m[5]) * part,
                      (m[3] * m[7] - m[4] * m[6]) * part, (m[1] * m[6] - m[0] * m[7]) * part, (m[0] * m[4] - m[1] * m[3]) * part } };
    return 1;
}

int placeOnFlat(const Flat *flat, double *x, double *y) { // 0: it is behind whoever looks
    const double *m = flat->v;
    double w = m[6] * *x + m[7] * *y + m[8], atX = m[0] * *x + m[1] * *y + m[2], atY = m[3] * *x + m[4] * *y + m[5];
    if (!(w > 1e-6)) return 0;
    *x = atX / w;
    *y = atY / w;
    return 1;
}

void boundsOnFlat(const Flat *flat, double *left, double *top, double *right, double *bottom) {
    double xs[4] = { *left, *right, *right, *left }, ys[4] = { *top, *top, *bottom, *bottom }, least[2] = { 1e9, 1e9 }, most[2] = { -1e9, -1e9 };
    for (int corner = 0; corner < 4; corner++) {
        if (!placeOnFlat(flat, &xs[corner], &ys[corner])) { least[0] = least[1] = -1e7; most[0] = most[1] = 1e7; break; }
        least[0] = fmin(least[0], xs[corner]); most[0] = fmax(most[0], xs[corner]);
        least[1] = fmin(least[1], ys[corner]); most[1] = fmax(most[1], ys[corner]);
    }
    *left = least[0]; *top = least[1]; *right = most[0]; *bottom = most[1];
}

// For an element whose box is at x, y, in another one whose box is `around` (left, top, width, height).
Flat flatFor(const Style *style, double x, double y, double width, double height, const Style *outer, const double around[4]) {
    double originX = x + pixelsOf(style->origin[0], width), originY = y + pixelsOf(style->origin[1], height);
    Space space = movedSpace(originX, originY, 0), next;
    if (outer && outer->perspective > 0) {
        double eyeX = around[0] + pixelsOf(outer->eye[0], around[2]), eyeY = around[1] + pixelsOf(outer->eye[1], around[3]);
        Space before = movedSpace(eyeX, eyeY, 0), depth = unmovedSpace(), after = movedSpace(-eyeX, -eyeY, 0);
        depth.v[3][2] = -1 / outer->perspective;
        before = joinedSpace(&before, &depth);
        before = joinedSpace(&before, &after);
        space = joinedSpace(&before, &space);
    }
    for (int index = 0; style->moves && index < style->moves->count; index++) { next = spaceOfStep(&style->moves->steps[index], width, height); space = joinedSpace(&space, &next); }
    next = movedSpace(-originX, -originY, 0);
    space = joinedSpace(&space, &next);
    return (Flat){ { space.v[0][0], space.v[0][1], space.v[0][3], space.v[1][0], space.v[1][1], space.v[1][3], space.v[3][0], space.v[3][1], space.v[3][3] } };
}

// MARK: - From one to another

static double part(double from, double to, double share) { return from + (to - from) * share; }

// Steps that are partly there, for something on its way. NULL is as if there were none.
const TurnSteps *joinedSteps(const TurnSteps *const parts[4], Pool *pool) {
    const TurnSteps *only = NULL;
    int count = 0, partCount = 0;
    for (int index = 0; index < 4; index++) if (parts[index]) { only = parts[index]; count += only->count; partCount++; }
    if (partCount < 2) return only;
    TurnSteps *steps = takeFromPool(pool, sizeof *steps + (size_t)count * sizeof steps->steps[0]);
    for (int index = 0; index < 4; index++) for (int step = 0; parts[index] && step < parts[index]->count; step++) steps->steps[steps->count++] = parts[index]->steps[step];
    return steps;
}

const TurnSteps *mixedSteps(const TurnSteps *from, const TurnSteps *to, double share, Pool *pool) {
    int fromCount = from ? from->count : 0, toCount = to ? to->count : 0, count = fromCount > toCount ? fromCount : toCount, areAlike = 1;
    if (!count) return NULL;
    for (int index = 0; index < fromCount && index < toCount; index++) {
        const TurnStep *one = &from->steps[index], *other = &to->steps[index];
        areAlike &= one->kind == other->kind && (one->kind != StepRotate || (one->numbers[0] == other->numbers[0] && one->numbers[1] == other->numbers[1] && one->numbers[2] == other->numbers[2]));
    }
    if (areAlike && count > 8) areAlike = fromCount == toCount;
    if (!areAlike) return share < 0.5 ? from : to;
    TurnSteps *steps = takeFromPool(pool, sizeof *steps + (size_t)count * sizeof steps->steps[0]);
    steps->count = count;
    for (int index = 0; index < count; index++) {
        const TurnStep *one = index < fromCount ? &from->steps[index] : NULL, *other = index < toCount ? &to->steps[index] : NULL;
        TurnStep usual = *(one ? one : other);
        memset(usual.move, 0, sizeof usual.move);
        if (usual.kind == StepScale) usual.numbers[0] = usual.numbers[1] = usual.numbers[2] = 1;
        else if (usual.kind == StepRotate) usual.numbers[3] = 0;
        else if (usual.kind == StepMatrix) for (int place = 0; place < 16; place++) usual.numbers[place] = place % 5 == 0;
        else if (usual.kind != StepPerspective) memset(usual.numbers, 0, sizeof usual.numbers);
        if (!one) one = &usual;
        if (!other) other = &usual;
        TurnStep *step = &steps->steps[index];
        step->kind = one->kind;
        for (int axis = 0; axis < 2; axis++) step->move[axis] = (Length){ part(one->move[axis].pixels, other->move[axis].pixels, share), part(one->move[axis].percent, other->move[axis].percent, share), 0 };
        for (int place = 0; place < 16; place++) step->numbers[place] = part(one->numbers[place], other->numbers[place], share);
    }
    return steps;
}
