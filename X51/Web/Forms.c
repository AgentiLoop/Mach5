// Forms: what is typed and chosen in a page, and what it sends.
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define FILE_NOTE "Files cannot be sent yet"
#define ARROW_ROOM 20           // for the mark of a choice

// MARK: - Controls of a document

static int hasName(const Node *node, const char *name) { return strcmp(node->name, name) == 0; }

static enum ControlKind kindOfInput(const char *type) {
    static const struct { const char *name; enum ControlKind kind; } kinds[] = {
        { "password", ControlSecret }, { "checkbox", ControlCheck }, { "radio", ControlRadio }, { "file", ControlFile }, { "submit", ControlSend },
        { "reset", ControlReset }, { "button", ControlPush }, { "image", ControlPicture }, { "hidden", ControlHidden }
    };
    for (size_t index = 0; type && index < sizeof kinds / sizeof kinds[0]; index++) if (isSameWord(type, kinds[index].name)) return kinds[index].kind;
    return ControlText;
}

static void setValue(Control *control, const char *text) {
    control->value.length = 0;
    addToBuffer(&control->value, text, strlen(text));
    control->caret = control->anchor = (int)control->value.length;
    control->canUndo = control->isTyping = 0;
}

// The text in an element, its spaces made one.
static const char *textIn(Document *document, Node *node) {
    Buffer text = { 0 };
    addToBuffer(&text, "", 0);
    for (Node *part = node; (part = nodeAfter(part, node));) for (const char *from = part->text ? part->text : ""; *from; from++) {
        if (!isBlank(*from)) addToBuffer(&text, from, 1); else if (text.length && text.bytes[text.length - 1] != ' ') addToBuffer(&text, " ", 1);
    }
    while (text.length && text.bytes[text.length - 1] == ' ') text.length--;
    const char *copy = copyToPool(&document->pool, text.bytes, text.length);
    freeBuffer(&text);
    return copy;
}

static Control *makeControl(Document *document, Node *node, Node *form) {
    const char *type = attributeOf(node, "type"), *size = attributeOf(node, "size");
    Control *control = node->control = takeFromPool(&document->pool, sizeof *control);
    control->node = node;
    control->form = form;
    if (hasName(node, "textarea")) control->kind = ControlArea;
    else if (hasName(node, "option")) control->kind = ControlOption;
    else if (hasName(node, "select")) {
        control->kind = ControlChoice;
        control->isMultiple = attributeOf(node, "multiple") != NULL;
        int rows = size ? atoi(size) : 0;
        control->rows = rows > 1 ? (rows > 100 ? 100 : rows) : control->isMultiple ? 4 : 0;
    } else if (hasName(node, "button")) control->kind = type && isSameWord(type, "button") ? ControlPush : type && isSameWord(type, "reset") ? ControlReset : ControlSend;
    else control->kind = kindOfInput(type);
    return control;
}

void addControl(Document *document, Node *node, Node *form) {
    if (!isAmong(node->name, "input textarea select button option")) return;
    Control *control = makeControl(document, node, form), **place = &document->controls;
    // The last one is looked for from the last document's: there can be thousands.
    static Document *last;
    static Control **end;
    if (last == document && document->controls) place = end;
    while (*place) place = &(*place)->next;     // another document was read in between, or they have another order now
    last = document;
    *place = control;
    end = &control->next;
}

static void setToStart(Control *control) {
    if (control->kind == ControlCheck || control->kind == ControlRadio) control->isOn = attributeOf(control->node, "checked") != NULL;
    if (control->kind == ControlOption) control->isOn = attributeOf(control->node, "selected") != NULL;
    setValue(control, control->label);
    if (control->kind == ControlOption) { const char *value = attributeOf(control->node, "value"); if (value) setValue(control, value); }
}

// One of those where only one can be shown is always chosen, the last that says so or the first.
static void settleChoice(Control *choice) {
    Control *chosen = NULL, *first = NULL;
    if (choice->isMultiple) return;
    for (Control *option = NULL; (option = optionAfter(choice, option));) {
        if (option->isOn) { if (chosen) chosen->isOn = 0; chosen = option; }
        if (!first && !isDisabled(option->node)) first = option;
    }
    if (!chosen && first && !choice->rows) first->isOn = 1;
}

static void finishControl(Document *document, Control *control) {
    const char *value = attributeOf(control->node, "value");
    if (control->kind == ControlOption) {
        const Node *around = control->node->parent;
        while (around && !hasName(around, "select")) around = around->parent;
        control->owner = around ? around->control : NULL;
        const char *label = attributeOf(control->node, "label");
        control->label = label && *label ? label : textIn(document, control->node);
    } else if (control->kind == ControlArea) control->label = control->node->first && control->node->first->text ? control->node->first->text : "";
    else control->label = value ? value : control->kind == ControlCheck || control->kind == ControlRadio ? "on" : "";
    setToStart(control);
}

void finishControls(Document *document) {
    for (Control *control = document->controls; control; control = control->next) finishControl(document, control);
    for (Control *control = document->controls; control; control = control->next) if (control->kind == ControlChoice) settleChoice(control);
}

Control *finishNewControls(Document *document, const Node *current) {
    Control *open = NULL;
    for (Control *control = document->controls; control; control = control->next) if (!control->label) finishControl(document, control);
    for (Control *control = document->controls; control; control = control->next) if (control->kind == ControlChoice) settleChoice(control);
    for (; current && !open; current = current->parent) if (current->control && current->control->kind == ControlOption) open = current->control;
    return open;
}

void freeControls(Document *document) {
    for (int isLoose = 0; isLoose < 2; isLoose++)
        for (Control *control = isLoose ? document->looseControls : document->controls; control; control = control->next) { freeBuffer(&control->value); freeBuffer(&control->before); }
    document->controls = document->looseControls = NULL;
}

void setControlValue(Control *control, const char *text) { if (strcmp(control->value.bytes ? control->value.bytes : "", text) != 0) setValue(control, text); }

Control *controlOf(Document *document, Node *node) {
    if (node->control || !isAmong(node->name, "input textarea select button option")) return node->control;
    Control *control = makeControl(document, node, NULL);
    control->next = document->looseControls;
    document->looseControls = control;
    finishControl(document, control);
    return control;
}

void renewControls(Document *document) {
    Control *before = document->controls, **last = &before, **end = &document->controls;
    document->hasMovedControls = 0;
    while (*last) last = &(*last)->next;
    *last = document->looseControls;
    for (Control *control = before; control; control = control->next) control->isListed = 0;
    // Their order is that of the elements, so the options of a choice follow it.
    Control *all = NULL;
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        Control *control = node->control;
        if (!isAmong(node->name, "input textarea select button option")) continue;
        document->looseControls = NULL;
        if (!control) control = controlOf(document, node);
        const char *started = control->label, *label = attributeOf(node, "label"), *value = attributeOf(node, "value");
        Node *form = node->parent, *choice = node->parent;
        while (form && !hasName(form, "form")) form = form->parent;
        while (choice && !hasName(choice, "select")) choice = choice->parent;
        if (form || !control->form || !isInDocument(document, control->form)) control->form = form;     // where tags are mixed up it is one it is not in
        control->owner = control->kind == ControlOption && choice ? controlOf(document, choice) : NULL;
        if (hasName(node, "input")) { // it may have become another kind
            const char *type = attributeOf(node, "type");
            control->kind = kindOfInput(type);
            if (value && strcmp(value, started) != 0) { if (strcmp(control->value.bytes, started) == 0) setValue(control, value); control->label = value; }
        }
        if (control->kind == ControlOption) {
            control->label = label && *label ? label : textIn(document, node);
            setControlValue(control, value ? value : control->label);
        }
        if (control->kind == ControlArea && !control->canUndo && strcmp(control->value.bytes, started) == 0) {
            const char *text = node->first && node->first->text ? node->first->text : "";
            if (strcmp(text, started) != 0) { control->label = text; setValue(control, text); }
        }
        control->isListed = 1;
        *end = control;     // the old list is not needed for finding any
        end = &control->nextListed;
        if (!all) all = control;
    }
    document->looseControls = NULL;
    for (Control *control = before, *next; control; control = next) { next = control->next; if (!control->isListed) { control->next = document->looseControls; document->looseControls = control; } }
    *end = NULL;
    for (Control *control = all; control; control = control->nextListed) control->next = control->nextListed;
    document->controls = all;
    for (Control *control = all; control; control = control->next) if (control->kind == ControlChoice) settleChoice(control);
}

int isField(const Node *node) {
    const Control *control = node->control;
    if (!control || control->kind > ControlFile) return 0;
    return !((control->kind == ControlCheck || control->kind == ControlRadio) && node->style->hasOwnLook);
}

int isDisabled(const Node *node) {
    if (attributeOf(node, "disabled")) return 1;
    for (const Node *around = node->parent, *inside = node; around; inside = around, around = around->parent) {
        if (hasName(node, "option") && hasName(around, "optgroup") && attributeOf(around, "disabled")) return 1;
        if (hasName(around, "fieldset") && attributeOf(around, "disabled") && !hasName(inside, "legend")) return 1;
    }
    return 0;
}

int isTyped(const Control *control) { return control->kind <= ControlArea; }

Control *optionAfter(const Control *choice, const Control *option) {
    for (Control *next = option ? option->next : choice->next; next && next->kind == ControlOption; next = next->next) if (next->owner == choice) return next;
    return NULL;
}

const char *chosenLabel(const Control *choice) {
    for (Control *option = NULL; (option = optionAfter(choice, option));) if (option->isOn) return option->label;
    return "";
}

void chooseOption(Control *option) {
    if (!option->owner || isDisabled(option->node)) return;
    if (option->owner->isMultiple) { option->isOn = !option->isOn; return; }
    for (Control *other = NULL; (other = optionAfter(option->owner, other));) other->isOn = other == option;
}

static Node *formOf(Document *document, const Control *control) {
    const char *named = attributeOf(control->node, "form");
    Node *form = named ? nodeWithIdentity(document, named) : NULL;
    return named ? (form && hasName(form, "form") ? form : NULL) : control->form;
}

// Whether two round ones are of a group, of which only one is on.
static int isGrouped(Document *document, const Control *one, const Control *other) {
    const char *name = attributeOf(one->node, "name"), *otherName = attributeOf(other->node, "name");
    return other->kind == ControlRadio && name && *name && otherName && strcmp(name, otherName) == 0 && formOf(document, one) == formOf(document, other);
}

Control *check(Document *document, Control *control) {
    Control *before = NULL;
    if (control->kind == ControlCheck) { control->isOn = !control->isOn; return NULL; }
    for (Control *other = document->controls; other; other = other->next) if (other != control && other->isOn && isGrouped(document, control, other)) { other->isOn = 0; before = other; }
    control->isOn = 1;
    return before;
}

void resetForm(Document *document, const Node *form) {
    for (Control *control = document->controls; control; control = control->next) {
        const Control *asked = control->owner ? control->owner : control;
        if (form && formOf(document, asked) == form && control->kind != ControlHidden) setToStart(control);
    }
    for (Control *control = document->controls; control; control = control->next) if (control->kind == ControlChoice) settleChoice(control);
}

Control *controlOfLabel(Document *document, Node *label) {
    const char *named = attributeOf(label, "for");
    if (named) { Node *node = nodeWithIdentity(document, named); return node ? node->control : NULL; }
    for (Node *node = label; (node = nodeAfter(node, label));) if (node->control && node->control->kind != ControlHidden && node->control->kind != ControlOption) return node->control;
    return NULL;
}

// MARK: - Typing

static int isWordPart(char character) { return isalnum((unsigned char)character) || character == '_' || (character & 0x80); }

int placeBeside(const Control *control, int place, int isForward, int isWord) {
    const char *text = control->value.bytes;
    int length = (int)control->value.length;
    if (isWord && control->kind == ControlSecret) return isForward ? length : 0;     // where words end is a secret too
    if (isForward) {
        if (isWord) { while (place < length && !isWordPart(text[place])) place++; while (place < length && isWordPart(text[place])) place++; return place; }
        if (place < length) place++;
        while (place < length && (text[place] & 0xC0) == 0x80) place++;
        return place;
    }
    if (isWord) { while (place > 0 && !isWordPart(text[place - 1])) place--; while (place > 0 && isWordPart(text[place - 1])) place--; return place; }
    if (place > 0) place--;
    while (place > 0 && (text[place] & 0xC0) == 0x80) place--;
    return place;
}

static int isLocked(const Control *control) { return attributeOf(control->node, "readonly") || isDisabled(control->node); }

static void replace(Control *control, int from, int to, const char *text, size_t length, int isTyping) {
    if (!isTyping || !control->isTyping) { // typing on is one thing to undo
        control->before.length = 0;
        addToBuffer(&control->before, control->value.bytes, control->value.length);
        control->canUndo = 1;
    }
    control->isTyping = isTyping;
    Buffer changed = { 0 };
    addToBuffer(&changed, control->value.bytes, (size_t)from);
    addToBuffer(&changed, text, length);
    addToBuffer(&changed, control->value.bytes + to, control->value.length - (size_t)to);
    freeBuffer(&control->value);
    control->value = changed;
    control->caret = control->anchor = from + (int)length;
}

static size_t countCharacters(const char *text, size_t length) {
    size_t count = 0;
    for (size_t index = 0; index < length; index++) count += (text[index] & 0xC0) != 0x80;
    return count;
}

void typeText(Control *control, const char *text, size_t length) {
    int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from;
    const char *limit = attributeOf(control->node, "maxlength");
    Buffer clean = { 0 };
    if (isLocked(control)) return;
    addToBuffer(&clean, "", 0);
    for (size_t index = 0; index < length; index++) {
        char character = text[index];
        if (character == '\r' && index + 1 < length && text[index + 1] == '\n') continue;
        if (character == '\r') character = '\n';
        if (character == '\n' && control->kind != ControlArea) { if (index + 1 < length) addToBuffer(&clean, " ", 1); continue; }
        if ((unsigned char)character >= ' ' || character == '\n' || character == '\t') addToBuffer(&clean, &character, 1);
    }
    if (limit && isdigit((unsigned char)*limit)) {
        size_t most = (size_t)atoi(limit), kept = countCharacters(control->value.bytes, control->value.length) - countCharacters(control->value.bytes + from, (size_t)(to - from));
        while (clean.length && kept + countCharacters(clean.bytes, clean.length) > most) { do clean.length--; while (clean.length && (clean.bytes[clean.length] & 0xC0) == 0x80); }
    }
    if (clean.length || from != to) replace(control, from, to, clean.bytes, clean.length, length == 1 && from == to);
    freeBuffer(&clean);
}

void eraseText(Control *control, int isForward, int isWord) {
    if (isLocked(control)) return;
    int isRange = control->caret != control->anchor;
    if (!isRange) control->anchor = placeBeside(control, control->caret, isForward, isWord);
    int from = control->caret < control->anchor ? control->caret : control->anchor, to = control->caret + control->anchor - from;
    if (from != to) replace(control, from, to, "", 0, !isRange && !isWord);
}

void undoTyping(Control *control) {
    if (!control->canUndo || isLocked(control)) return;
    Buffer swap = control->value;       // once more brings it back
    control->value = control->before;
    control->before = swap;
    control->isTyping = 0;
    control->caret = control->anchor = (int)control->value.length;
}

// MARK: - Lines in a field

unsigned shownCharacter(const Control *control, const char **text) {
    unsigned character = nextCharacter(text);
    return control->kind == ControlSecret ? 0x2022 : character;
}

static double advanceIn(const Item *item, unsigned character) {
    const Style *style = item->style;
    return character == '\t' ? 8 * advanceOf(&style->font, ' ') : advanceOf(&style->font, character) + style->letterSpacing;
}

void fieldLineAt(const Item *item, int from, FieldLine *line) {
    const Control *control = item->node->control;
    const char *start = control->value.bytes, *end = start + control->value.length, *at = start + from, *room = NULL;
    const char *wrap = attributeOf(control->node, "wrap");
    int wraps = item->style->whiteSpace != SpacePre && item->style->whiteSpace != SpaceNoWrap && !(wrap && isSameWord(wrap, "off"));
    double width = 0;
    *line = (FieldLine){ from, (int)control->value.length, -1 };
    if (control->kind != ControlArea) return;
    while (at < end) {
        const char *here = at;
        unsigned character = nextCharacter(&at);
        if (character == '\n') { line->end = (int)(here - start); line->next = line->end + 1; return; }
        if (character == ' ' || character == '\t') { width += advanceIn(item, character); room = at; continue; }    // spaces may stand out
        width += advanceIn(item, character);
        if (wraps && width > item->width - 1 && here > start + from) {
            line->end = line->next = (int)((room ? room : here) - start);
            return;
        }
    }
}

double fieldLineHeight(const Style *style) {
    if (style->lineHeight.isAuto) return usualLineHeight(&style->font);
    return style->lineHeight.pixels + style->lineHeight.percent * style->font.size / 100;
}

double fieldTop(const Item *item) {
    const Control *control = item->node->control;
    if (control->kind == ControlArea || (control->kind == ControlChoice && control->rows)) return -control->scrolledDown;
    return floor((item->height - fieldLineHeight(item->style)) / 2 + 0.5);
}

double fieldStart(const Item *item, double width) {
    double room = item->width - width;
    if (room <= 0 || item->style->textAlign == AlignLeft) return -item->node->control->scrolledAcross;
    return item->style->textAlign == AlignCenter ? room / 2 : room - 1;
}

double widthInField(const Item *item, int from, int to) {
    const Control *control = item->node->control;
    double width = 0;
    for (const char *at = control->value.bytes + from, *end = control->value.bytes + to; at < end;) width += advanceIn(item, shownCharacter(control, &at));
    return width;
}

int fieldPlaceAt(const Item *item, double x, double y) {
    const Control *control = item->node->control;
    double top = fieldTop(item), height = fieldLineHeight(item->style);
    FieldLine line;
    fieldLineAt(item, 0, &line);
    while (line.next >= 0 && y >= top + height) { fieldLineAt(item, line.next, &line); top += height; }
    double at = fieldStart(item, widthInField(item, line.start, line.end));
    const char *start = control->value.bytes, *end = start + line.end;
    for (const char *place = start + line.start; place < end;) {
        const char *here = place;
        double advance = advanceIn(item, shownCharacter(control, &place));
        if (x < at + advance / 2) return (int)(here - start);
        at += advance;
    }
    // The last place of a line that goes on belongs to the next one.
    return line.next == line.end && line.end > line.start ? placeBeside(control, line.end, 0, 0) : line.end;
}

// The line the caret is in, and which one that is.
static int lineOfCaret(const Item *item, FieldLine *line) {
    int number = 0, caret = item->node->control->caret;
    fieldLineAt(item, 0, line);
    while (line->next >= 0 && caret >= line->next) { fieldLineAt(item, line->next, line); number++; }
    return number;
}

void showCaret(const Item *item) {
    Control *control = item->node->control;
    FieldLine line;
    int number = lineOfCaret(item, &line);
    double height = fieldLineHeight(item->style), x = widthInField(item, line.start, control->caret < line.end ? control->caret : line.end), whole = widthInField(item, line.start, line.end) + 2;
    if (control->kind == ControlArea) {
        if (number * height < control->scrolledDown) control->scrolledDown = number * height;
        if ((number + 1) * height > control->scrolledDown + item->height) control->scrolledDown = (number + 1) * height - item->height;
        if (control->scrolledDown < 0) control->scrolledDown = 0;
    }
    if (x < control->scrolledAcross) control->scrolledAcross = x > 20 ? x - 20 : 0;
    if (x + 2 > control->scrolledAcross + item->width) control->scrolledAcross = x + 2 - item->width;
    if (whole <= item->width) control->scrolledAcross = 0;
}

void moveCaretDown(const Item *item, int lines, int selects) {
    Control *control = item->node->control;
    FieldLine line;
    int number = lineOfCaret(item, &line) + lines;
    double x = fieldStart(item, widthInField(item, line.start, line.end)) + widthInField(item, line.start, control->caret);
    if (number < 0) control->caret = 0;
    else {
        FieldLine last;
        int count = 1;
        for (fieldLineAt(item, 0, &last); last.next >= 0; count++) fieldLineAt(item, last.next, &last);
        if (number >= count) control->caret = (int)control->value.length;
        else control->caret = fieldPlaceAt(item, x, fieldTop(item) + (number + 0.5) * fieldLineHeight(item->style));
    }
    if (!selects) control->anchor = control->caret;
    control->isTyping = 0;
}

void sizeOfField(const Node *node, double *width, double *height) {
    const Control *control = node->control;
    const Style *style = node->style;
    const char *columns = attributeOf(node, control->kind == ControlArea ? "cols" : "size"), *rows = attributeOf(node, "rows");
    double letter = style->font.size * (isFixedFont(&style->font) ? 0.6 : 0.55), line = fieldLineHeight(style);
    *height = line;
    *width = 0;
    if (control->kind == ControlCheck || control->kind == ControlRadio) { *width = *height = 11 * style->zoom; return; }
    if (control->kind == ControlFile) { *width = widthOfText(&style->font, style->letterSpacing, FILE_NOTE, (int)strlen(FILE_NOTE)) + 2; return; }
    if (control->kind == ControlChoice) {
        for (Control *option = NULL; (option = optionAfter(control, option));) {
            double own = widthOfText(&style->font, style->letterSpacing, option->label, (int)strlen(option->label)) + 2;
            if (own > *width) *width = own;
        }
        if (!control->rows) *width += style->hasOwnLook ? 0 : ARROW_ROOM * style->zoom; else *height = line * control->rows;
        return;
    }
    int count = columns && atoi(columns) > 0 ? atoi(columns) : 20;
    *width = floor(letter * (count > 1000 ? 1000 : count) + 0.5);
    if (control->kind == ControlArea) { int lines = rows && atoi(rows) > 0 ? atoi(rows) : 2; *height = line * (lines > 1000 ? 1000 : lines); }
}

// MARK: - The list of a choice

void openChoices(ChoiceList *list, Control *choice, double x, double y, double fieldWidth, double fieldHeight, double width, double height) {
    static const FontChoice font = { 14, 400, 0, FAMILY_SYSTEM, 0 };
    const Node *group = NULL;
    closeChoices(list);
    list->choice = choice;
    list->under = -1;
    list->width = fieldWidth;
    for (Control *option = NULL; (option = optionAfter(choice, option));) {
        const Node *around = option->node->parent;
        if (hasName(around, "optgroup") && around != group) {
            const char *label = attributeOf(around, "label");
            list->rows = growList(list->rows, list->count, sizeof *list->rows);
            list->rows[list->count++] = (ChoiceRow){ NULL, label ? label : "" };
        }
        group = around;
        list->rows = growList(list->rows, list->count, sizeof *list->rows);
        if (option->isOn) list->under = list->count;
        list->rows[list->count++] = (ChoiceRow){ option, option->label };
        double own = widthOfText(&font, 0, option->label, (int)strlen(option->label)) + 44;
        if (own > list->width) list->width = own;
    }
    if (!list->count) return;
    // Below the field, or above it if there is more room.
    double below = height - y - fieldHeight - 4, above = y - 4, room = below >= above || below >= list->count * CHOICE_ROW + 8 ? below : above;
    list->visible = (int)((room - 8) / CHOICE_ROW);
    if (list->visible > list->count) list->visible = list->count;
    if (list->visible < 1) list->visible = 1;
    if (list->visible > 24) list->visible = 24;
    if (list->width > width - 4) list->width = width - 4;
    list->height = list->visible * CHOICE_ROW + 8;
    list->x = x + list->width > width - 2 ? width - 2 - list->width : x < 2 ? 2 : x;
    list->y = room == below ? y + fieldHeight + 1 : y - list->height - 1;
    moveChoice(list, 0);
}

void closeChoices(ChoiceList *list) { free(list->rows); memset(list, 0, sizeof *list); }

int choiceAt(const ChoiceList *list, double x, double y) {
    if (!list->rows || x < list->x || x >= list->x + list->width || y < list->y + 4 || y >= list->y + list->height - 4) return -1;
    int row = list->first + (int)((y - list->y - 4) / CHOICE_ROW);
    return row < list->count && list->rows[row].option && !isDisabled(list->rows[row].option->node) ? row : -1;
}

void moveChoice(ChoiceList *list, int rows) {
    for (int left = abs(rows), row = list->under; left; ) {
        row += rows > 0 ? 1 : -1;
        if (row < 0 || row >= list->count) break;
        if (list->rows[row].option && !isDisabled(list->rows[row].option->node)) { list->under = row; left--; }
    }
    if (list->under < 0) return;
    if (list->under < list->first) list->first = list->under;
    if (list->under >= list->first + list->visible) list->first = list->under - list->visible + 1;
}

// MARK: - Sending

typedef struct { const char *name, *value; int isFile; } Entry;

static Entry *addEntry(Entry *entries, int *count, const char *name, const char *value, int isFile) {
    entries = growList(entries, *count, sizeof *entries);
    entries[(*count)++] = (Entry){ name, value, isFile };
    return entries;
}

static void addEncoded(Buffer *text, const char *value) {
    for (; *value; value++) {
        char code[4];
        if (*value == '\r') continue;
        if (*value == '\n') addToBuffer(text, "%0D%0A", 6);
        else if (*value == ' ') addToBuffer(text, "+", 1);
        else if (isalnum((unsigned char)*value) || strchr("*-._", *value)) addToBuffer(text, value, 1);
        else { snprintf(code, sizeof code, "%%%02X", (unsigned char)*value); addToBuffer(text, code, 3); }
    }
}

// A name between quotes in the head of a part.
static void addQuoted(Buffer *text, const char *name) {
    for (; *name; name++) if (*name == '"') addToBuffer(text, "%22", 3); else if (*name == '\n') addToBuffer(text, "%0D%0A", 6); else if (*name != '\r') addToBuffer(text, name, 1);
}

static void addText(Buffer *text, const char *added) { addToBuffer(text, added, strlen(added)); }

int submitForm(Document *document, Node *form, const Control *button, int x, int y, const char *pageAddress, Submission *submission) {
    const char *method = button && attributeOf(button->node, "formmethod") ? attributeOf(button->node, "formmethod") : attributeOf(form, "method");
    const char *action = button && attributeOf(button->node, "formaction") ? attributeOf(button->node, "formaction") : attributeOf(form, "action");
    const char *kind = button && attributeOf(button->node, "formenctype") ? attributeOf(button->node, "formenctype") : attributeOf(form, "enctype");
    Entry *entries = NULL;
    int count = 0;
    char places[2][16];
    memset(submission, 0, sizeof *submission);
    while (action && isBlank(*action)) action++;
    if (method && isSameWord(method, "dialog")) return 0;
    if (action && *action) { if (!resolveAddress(document->address ? document->address : pageAddress, action, submission->address, sizeof submission->address)) return 0; }
    else if (strlen(pageAddress) < sizeof submission->address) strcpy(submission->address, pageAddress);
    submission->address[strcspn(submission->address, "#")] = 0;
    submission->isPost = method && isSameWord(method, "post");

    snprintf(places[0], sizeof places[0], "%d", x);
    snprintf(places[1], sizeof places[1], "%d", y);
    for (Control *control = document->controls; control; control = control->next) {
        const char *name = attributeOf(control->node, "name");
        if (control->kind == ControlOption || formOf(document, control) != form || isDisabled(control->node)) continue;
        if (control->kind == ControlPicture && control == button) { // the place in it that was clicked
            for (int axis = 0; axis < 2; axis++) {
                Buffer whole = { 0 };
                if (name && *name) { addText(&whole, name); addText(&whole, "."); }
                addText(&whole, axis ? "y" : "x");
                entries = addEntry(entries, &count, copyToPool(&document->pool, whole.bytes, whole.length), places[axis], 0);
                freeBuffer(&whole);
            }
            continue;
        }
        if (!name || !*name) continue;
        switch (control->kind) {
        case ControlSend: if (control == button) entries = addEntry(entries, &count, name, control->value.bytes, 0); break;
        case ControlReset: case ControlPush: case ControlPicture: break;
        case ControlCheck: case ControlRadio: if (control->isOn) entries = addEntry(entries, &count, name, control->value.bytes, 0); break;
        case ControlFile: entries = addEntry(entries, &count, name, "", 1); break;
        case ControlHidden: entries = addEntry(entries, &count, name, isSameWord(name, "_charset_") ? "UTF-8" : control->value.bytes, 0); break;
        case ControlChoice: for (Control *option = NULL; (option = optionAfter(control, option));) if (option->isOn && !isDisabled(option->node)) entries = addEntry(entries, &count, name, option->value.bytes, 0); break;
        default: entries = addEntry(entries, &count, name, control->value.bytes, 0); break;
        }
    }

    Buffer *body = &submission->body;
    addToBuffer(body, "", 0);
    if (submission->isPost && kind && isSameWord(kind, "multipart/form-data")) {
        char border[48];
        for (unsigned number = 1000;; number++) { // one that is nowhere in what is sent
            int isUsed = 0;
            snprintf(border, sizeof border, "----------------X51Form%u", number);
            for (int index = 0; index < count && !isUsed; index++) isUsed = strstr(entries[index].value, border) || strstr(entries[index].name, border);
            if (!isUsed) break;
        }
        for (int index = 0; index < count; index++) {
            addText(body, "--"); addText(body, border);
            addText(body, "\r\nContent-Disposition: form-data; name=\""); addQuoted(body, entries[index].name); addText(body, "\"");
            if (entries[index].isFile) addText(body, "; filename=\"\"\r\nContent-Type: application/octet-stream");
            addText(body, "\r\n\r\n");
            for (const char *from = entries[index].value; *from; from++) if (*from == '\n') addText(body, "\r\n"); else if (*from != '\r') addToBuffer(body, from, 1);
            addText(body, "\r\n");
        }
        addText(body, "--"); addText(body, border); addText(body, "--\r\n");
        snprintf(submission->kind, sizeof submission->kind, "multipart/form-data; boundary=%s", border);
    } else {
        for (int index = 0; index < count; index++) {
            if (index) addToBuffer(body, "&", 1);
            addEncoded(body, entries[index].name);
            addToBuffer(body, "=", 1);
            addEncoded(body, entries[index].value);
        }
        strcpy(submission->kind, "application/x-www-form-urlencoded");
    }
    free(entries);
    if (submission->isPost) return 1;
    // It goes into the address, in place of what was asked there.
    submission->address[strcspn(submission->address, "?")] = 0;
    size_t length = strlen(submission->address);
    int fits = length + body->length + 2 < sizeof submission->address;
    if (fits) { submission->address[length] = '?'; memcpy(submission->address + length + 1, body->bytes, body->length + 1); }
    freeBuffer(body);
    return fits;
}

Control *missingAnswer(Document *document, const Node *form) {
    for (Control *control = document->controls; control; control = control->next) {
        if (!attributeOf(control->node, "required") || formOf(document, control) != form || isDisabled(control->node) || control->kind > ControlFile) continue;
        int isAnswered = control->kind == ControlChoice ? 0 : control->kind == ControlCheck || control->kind == ControlRadio ? control->isOn : control->value.length > 0;
        if (control->kind == ControlRadio) for (Control *other = document->controls; other; other = other->next) isAnswered |= other->isOn && isGrouped(document, control, other);
        if (control->kind == ControlChoice) for (Control *option = NULL; (option = optionAfter(control, option));) isAnswered |= option->isOn && option->value.length > 0;
        if (!isAnswered) return control;
    }
    return NULL;
}

Control *usualButton(Document *document, const Node *form, int *isAlone) {
    int lines = 0;
    Control *button = NULL;
    for (Control *control = document->controls; control; control = control->next) {
        if (formOf(document, control) != form) continue;
        lines += control->kind == ControlText || control->kind == ControlSecret;
        if (!button && (control->kind == ControlSend || control->kind == ControlPicture)) button = control;
    }
    *isAlone = lines == 1;
    return button;
}
