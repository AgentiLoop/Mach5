// Rows of text in several styles (Rows.h).
#include <stdlib.h>
#include <string.h>
#include "Rows.h"

Row *addRow(Rows *rows) {
    if (rows->count % 32 == 0) rows->rows = mustHave(realloc(rows->rows, (size_t)(rows->count + 32) * sizeof *rows->rows));
    Row *row = &rows->rows[rows->count++];
    memset(row, 0, sizeof *row);
    return row;
}

void addSpan(Row *row, const char *text, size_t length, X51ScreenStyle style, int link) {
    Span *last = row->spanCount ? &row->spans[row->spanCount - 1] : NULL;
    if (!length) return;
    x51AddBytes(&row->text, text, length);
    if (last && last->link == link && last->style.ink == style.ink && last->style.paper == style.paper && last->style.marks == style.marks) { last->length += length; return; }
    if (row->spanCount % 8 == 0) row->spans = mustHave(realloc(row->spans, (size_t)(row->spanCount + 8) * sizeof *row->spans));
    row->spans[row->spanCount++] = (Span){ length, style, link };
}
void addWords(Row *row, const char *text, X51ScreenStyle style) { addSpan(row, text, strlen(text), style, 0); }

void addPart(Row *row, const Row *from, size_t start, size_t end) {
    size_t place = 0;
    for (int index = 0; index < from->spanCount && place < end; index++) {
        const Span *span = &from->spans[index];
        size_t first = place > start ? place : start, last = place + span->length < end ? place + span->length : end;
        if (first < last) addSpan(row, from->text.bytes + first, last - first, span->style, span->link);
        place += span->length;
    }
}

int addLink(Rows *rows, const char *address, size_t length) {
    rows->links = mustHave(realloc(rows->links, (size_t)(rows->linkCount + 1) * sizeof *rows->links));
    rows->links[rows->linkCount++] = mustHave(strndup(address, length));
    return rows->linkCount;
}

void freeRow(Row *row) { x51FreeText(&row->text); free(row->spans); memset(row, 0, sizeof *row); }
void freeRows(Rows *rows) {
    while (rows->count) freeRow(&rows->rows[--rows->count]);
    while (rows->linkCount) free(rows->links[--rows->linkCount]);
    free(rows->rows);
    free(rows->links);
    *rows = (Rows){ NULL, 0, NULL, 0 };
}

int widthOf(const char *text, size_t length) {
    int width = 0;
    for (const char *end = text + length; text < end && *text;) width += x51LetterWidth(x51ReadLetter(&text));
    return width;
}

size_t fitWidth(const char *text, size_t length, int width) {
    const char *place = text, *end = text + length;
    for (int used = 0; place < end;) {
        const char *before = place;
        used += x51LetterWidth(x51ReadLetter(&place));
        if (used > width && before > text) return (size_t)(before - text);
    }
    return length;
}

void addRowsOf(Rows *rows, const Row *row, int width, const char *indent) {
    size_t start = 0;
    int inside = width - (int)strlen(indent), isFirst = 1;
    do {
        size_t end = start + fitWidth(x51TextOf(&row->text) + start, row->text.length - start, isFirst || inside < 1 ? width : inside);
        Row *added = addRow(rows);
        added->paper = row->paper;
        if (!isFirst && inside > 0) addWords(added, indent, (X51ScreenStyle){ 0, 0, 0 });
        addPart(added, row, start, end);
        start = end;
        isFirst = 0;
    } while (start < row->text.length);
}
