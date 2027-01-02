// Style sheets: reading them, finding the rules an element matches, and what follows for its style.
#include <ctype.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"
#include "Colors.h"
#include "Usual.h"

// The properties there are, with what of a style each decides and whether elements get it from
// the one around them.
#define PROPERTIES(X) \
    X(Color, "color", color, 1) X(Font, "font", font, 1) X(FontSize, "font-size", font.size, 1) X(FontWeight, "font-weight", font.weight, 1) \
    X(FontStyle, "font-style", font.isItalic, 1) X(FontFamily, "font-family", font.family, 1) X(Direction, "direction", isRightToLeft, 1) X(TextFillColor, "-webkit-text-fill-color", fillColor, 1) X(TableLayout, "table-layout", hasFixedTable, 0) X(ContainerType, "container-type", isContainer, 0) X(ContainerName, "container-name", containerName, 0) X(ContainerProperty, "container", isContainer, 0) X(NumericFont, "font-variant-numeric", font.scale, 1) X(OverflowWrap, "overflow-wrap", breaksWords, 1) X(WordWrap, "word-wrap", breaksWords, 1) X(WordBreak, "word-break", breaksWords, 1) X(TextWrap, "text-wrap", isBalanced, 1) X(TextWrapStyle, "text-wrap-style", isBalanced, 1) X(LineHeight, "line-height", lineHeight, 1) \
    X(LetterSpacing, "letter-spacing", letterSpacing, 1) X(TextIndent, "text-indent", textIndent, 1) X(TextAlign, "text-align", textAlign, 1) \
    X(WhiteSpaceProperty, "white-space", whiteSpace, 1) X(TextTransform, "text-transform", textCase, 1) X(ListStyleProperty, "list-style", listStyle, 1) \
    X(ListStyleType, "list-style-type", listStyle, 1) X(Visibility, "visibility", isHidden, 1) X(TextDecoration, "text-decoration", decoration, 0) \
    X(TextDecorationLine, "text-decoration-line", decoration, 0) X(TextDecorationColor, "text-decoration-color", ruling, 0) X(TextDecorationStyle, "text-decoration-style", ruling, 0) X(TextDecorationThickness, "text-decoration-thickness", ruling, 0) X(TextUnderlineOffset, "text-underline-offset", ruling.offset, 1) X(WordSpacing, "word-spacing", wordSpacing, 1) X(DisplayProperty, "display", display, 0) X(PositionProperty, "position", position, 0) \
    X(VerticalAlignProperty, "vertical-align", verticalAlign, 0) X(Background, "background", background, 0) X(BackgroundColor, "background-color", background, 0) \
    X(BackgroundImage, "background-image", backdrop, 0) X(BackgroundPosition, "background-position", backdrop, 0) X(BackgroundPositionX, "background-position-x", backdrop, 0) \
    X(BackgroundPositionY, "background-position-y", backdrop, 0) X(BackgroundSize, "background-size", backdrop, 0) X(BackgroundRepeat, "background-repeat", backdrop, 0) X(BackgroundClip, "background-clip", backdrop, 0) X(BackgroundOrigin, "background-origin", backdrop, 0) \
    X(ObjectFitProperty, "object-fit", objectFit, 0) X(ObjectPosition, "object-position", objectPlace, 0) X(AspectRatio, "aspect-ratio", ratio, 0) \
    X(Margin, "margin", margin, 0) X(MarginTop, "margin-top", margin[SideTop], 0) X(MarginRight, "margin-right", margin[SideRight], 0) \
    X(MarginBottom, "margin-bottom", margin[SideBottom], 0) X(MarginLeft, "margin-left", margin[SideLeft], 0) \
    X(MarginBlock, "margin-block", margin, 0) X(MarginInline, "margin-inline", margin, 0) \
    X(Padding, "padding", padding, 0) X(PaddingTop, "padding-top", padding[SideTop], 0) X(PaddingRight, "padding-right", padding[SideRight], 0) \
    X(PaddingBottom, "padding-bottom", padding[SideBottom], 0) X(PaddingLeft, "padding-left", padding[SideLeft], 0) \
    X(PaddingBlock, "padding-block", padding, 0) X(PaddingInline, "padding-inline", padding, 0) \
    X(Inset, "inset", offsets, 0) X(InsetInline, "inset-inline", offsets, 0) X(InsetBlock, "inset-block", offsets, 0) X(Top, "top", offsets[SideTop], 0) X(Right, "right", offsets[SideRight], 0) X(Bottom, "bottom", offsets[SideBottom], 0) X(Left, "left", offsets[SideLeft], 0) \
    X(Border, "border", borders, 0) X(BorderTop, "border-top", borders[SideTop], 0) X(BorderRight, "border-right", borders[SideRight], 0) \
    X(BorderBottom, "border-bottom", borders[SideBottom], 0) X(BorderLeft, "border-left", borders[SideLeft], 0) \
    X(BorderWidth, "border-width", borders, 0) X(BorderStyle, "border-style", borders, 0) X(BorderColor, "border-color", borders, 0) \
    X(BorderTopWidth, "border-top-width", borders[SideTop], 0) X(BorderRightWidth, "border-right-width", borders[SideRight], 0) \
    X(BorderBottomWidth, "border-bottom-width", borders[SideBottom], 0) X(BorderLeftWidth, "border-left-width", borders[SideLeft], 0) \
    X(BorderTopColor, "border-top-color", borders[SideTop], 0) X(BorderRightColor, "border-right-color", borders[SideRight], 0) \
    X(BorderBottomColor, "border-bottom-color", borders[SideBottom], 0) X(BorderLeftColor, "border-left-color", borders[SideLeft], 0) \
    X(BorderTopStyle, "border-top-style", borders[SideTop], 0) X(BorderRightStyle, "border-right-style", borders[SideRight], 0) \
    X(BorderBottomStyle, "border-bottom-style", borders[SideBottom], 0) X(BorderLeftStyle, "border-left-style", borders[SideLeft], 0) \
    X(BorderRadius, "border-radius", radius, 0) X(Width, "width", width, 0) X(Height, "height", height, 0) X(MinWidth, "min-width", leastWidth, 0) \
    X(MaxWidth, "max-width", mostWidth, 0) X(MinHeight, "min-height", leastHeight, 0) X(MaxHeight, "max-height", mostHeight, 0) \
    X(BoxSizing, "box-sizing", isBorderBox, 0) X(Overflow, "overflow", overflow, 0) X(OverflowY, "overflow-y", overflow, 0) X(OverflowX, "overflow-x", cutsAcross, 0) X(Opacity, "opacity", opacity, 0) X(Zoom, "zoom", zoom, 0) X(Appearance, "appearance", hasOwnLook, 0) \
    X(Fill, "fill", ink, 1) X(FillOpacity, "fill-opacity", ink, 1) X(FillRule, "fill-rule", ink, 1) X(ClipRule, "clip-rule", ink, 1) X(Stroke, "stroke", ink, 1) X(StrokeOpacity, "stroke-opacity", ink, 1) \
    X(StrokeWidth, "stroke-width", ink, 1) X(StrokeLinecap, "stroke-linecap", ink, 1) X(StrokeLinejoin, "stroke-linejoin", ink, 1) X(StrokeMiterlimit, "stroke-miterlimit", ink, 1) \
    X(StrokeDasharray, "stroke-dasharray", ink, 1) X(StrokeDashoffset, "stroke-dashoffset", ink, 1) X(TextAnchor, "text-anchor", ink, 1) \
    X(StopColor, "stop-color", stopColor, 0) X(StopOpacity, "stop-opacity", stopOpacity, 0) X(ClipPath, "clip-path", cut, 0) X(Filter, "filter", filter, 0) \
    X(Mask, "mask", mask, 0) X(MaskImage, "mask-image", mask, 0) X(MaskSize, "mask-size", mask, 0) X(MaskPosition, "mask-position", mask, 0) X(MaskRepeat, "mask-repeat", mask, 0) X(MaskClip, "mask-clip", mask, 0) X(MaskOrigin, "mask-origin", mask, 0) X(MaskComposite, "mask-composite", mask, 0) \
    X(BoxShadow, "box-shadow", shadows, 0) X(TextShadow, "text-shadow", textShadows, 1) X(BackdropFilter, "backdrop-filter", filters[1], 0) \
    X(Outline, "outline", outline, 0) X(OutlineWidth, "outline-width", outline, 0) X(OutlineStyle, "outline-style", outline, 0) X(OutlineColor, "outline-color", outline, 0) X(OutlineOffset, "outline-offset", outlineOffset, 0) \
    X(BorderTopLeftRadius, "border-top-left-radius", radius[0], 0) X(BorderTopRightRadius, "border-top-right-radius", radius[1], 0) X(BorderBottomRightRadius, "border-bottom-right-radius", radius[2], 0) X(BorderBottomLeftRadius, "border-bottom-left-radius", radius[3], 0) \
    X(Float, "float", floating, 0) X(Clear, "clear", clear, 0) X(ZIndex, "z-index", hasLevel, 0) X(Isolation, "isolation", isIsolated, 0) X(PointerEvents, "pointer-events", isPassed, 1) X(Transform, "transform", ownMoves[3], 0) X(Translate, "translate", ownMoves[0], 0) X(Rotate, "rotate", ownMoves[1], 0) X(Scale, "scale", ownMoves[2], 0) X(Transition, "transition", transitions, 0) X(TransitionProperty, "transition-property", transitions, 0) X(TransitionDuration, "transition-duration", transitions, 0) X(TransitionDelay, "transition-delay", transitions, 0) X(TransitionEase, "transition-timing-function", transitions, 0) \
    X(Animation, "animation", animations, 0) X(AnimationName, "animation-name", animations, 0) X(AnimationDuration, "animation-duration", animations, 0) X(AnimationDelay, "animation-delay", animations, 0) X(AnimationEase, "animation-timing-function", animations, 0) \
    X(AnimationTimes, "animation-iteration-count", animations, 0) X(AnimationDirection, "animation-direction", animations, 0) X(AnimationFill, "animation-fill-mode", animations, 0) X(AnimationState, "animation-play-state", animations, 0) \
    X(TransformOrigin, "transform-origin", origin, 0) X(Perspective, "perspective", perspective, 0) X(PerspectiveOrigin, "perspective-origin", eye, 0) X(Content, "content", content, 0) \
    X(BorderCollapse, "border-collapse", collapsesBorders, 1) X(BorderSpacing, "border-spacing", spacing, 1) \
    X(FlexDirection, "flex-direction", isColumn, 0) X(FlexWrap, "flex-wrap", wraps, 0) X(FlexFlow, "flex-flow", wraps, 0) X(Flex, "flex", grow, 0) \
    X(FlexGrow, "flex-grow", grow, 0) X(FlexShrink, "flex-shrink", shrink, 0) X(FlexBasis, "flex-basis", basis, 0) X(Order, "order", order, 0) \
    X(JustifyContent, "justify-content", justifyContent, 0) X(AlignContent, "align-content", alignContent, 0) X(PlaceContent, "place-content", alignContent, 0) \
    X(JustifyItems, "justify-items", justifyItems, 0) X(AlignItems, "align-items", alignItems, 0) X(PlaceItems, "place-items", alignItems, 0) \
    X(JustifySelf, "justify-self", justifySelf, 0) X(AlignSelf, "align-self", alignSelf, 0) X(PlaceSelf, "place-self", alignSelf, 0) \
    X(Gap, "gap", gap, 0) X(GridGap, "grid-gap", gap, 0) X(ColumnGap, "column-gap", gap[0], 0) X(GridColumnGap, "grid-column-gap", gap[0], 0) X(RowGap, "row-gap", gap[1], 0) X(GridRowGap, "grid-row-gap", gap[1], 0) \
    X(GridTemplate, "grid-template", areas, 0) X(GridTemplateAreas, "grid-template-areas", areas, 0) X(GridTemplateColumns, "grid-template-columns", columns, 0) X(GridTemplateRows, "grid-template-rows", rows, 0) \
    X(GridArea, "grid-area", area, 0) X(GridColumn, "grid-column", columnLines, 0) X(GridRow, "grid-row", rowLines, 0) \
    X(GridColumnStart, "grid-column-start", columnLines.start, 0) X(GridColumnEnd, "grid-column-end", columnLines.end, 0) \
    X(GridRowStart, "grid-row-start", rowLines.start, 0) X(GridRowEnd, "grid-row-end", rowLines.end, 0)

#define NUMBER(identifier, name, member, isInherited) Property##identifier,
enum Property { PROPERTIES(NUMBER) PropertyCount, PropertyCustom };
#define DESCRIPTION(identifier, name, member, isInherited) { name, offsetof(Style, member), sizeof(((Style *)0)->member), isInherited },
static const struct { const char *name; size_t offset, size; int isInherited; } properties[] = { PROPERTIES(DESCRIPTION) };

// Names for sides and sizes that go by the direction of the text, which is always from left to right here.
static const struct { const char *name, *usual; } aliases[] = {
    { "margin-inline-start", "margin-left" }, { "margin-inline-end", "margin-right" }, { "margin-block-start", "margin-top" }, { "margin-block-end", "margin-bottom" },
    { "padding-inline-start", "padding-left" }, { "padding-inline-end", "padding-right" }, { "padding-block-start", "padding-top" }, { "padding-block-end", "padding-bottom" },
    { "inset-inline-start", "left" }, { "inset-inline-end", "right" }, { "inset-block-start", "top" }, { "inset-block-end", "bottom" },
    { "border-inline-start", "border-left" }, { "border-inline-end", "border-right" }, { "border-block-start", "border-top" }, { "border-block-end", "border-bottom" },
    { "inline-size", "width" }, { "block-size", "height" }, { "min-inline-size", "min-width" }, { "max-inline-size", "max-width" }, { "min-block-size", "min-height" }, { "max-block-size", "max-height" },
    { "-webkit-appearance", "appearance" }, { "-moz-appearance", "appearance" }, { "-webkit-box-flex", "flex-grow" }, { "-webkit-flex", "flex" }, { "-webkit-align-items", "align-items" }, { "-webkit-justify-content", "justify-content" }, { "-webkit-transform", "transform" }, { "-webkit-transform-origin", "transform-origin" }, { "-webkit-perspective", "perspective" }, { "-webkit-transition", "transition" }, { "-webkit-animation", "animation" }, { "-webkit-animation-name", "animation-name" }, { "-webkit-animation-duration", "animation-duration" }, { "-webkit-animation-delay", "animation-delay" }, { "-webkit-animation-iteration-count", "animation-iteration-count" }, { "-webkit-animation-timing-function", "animation-timing-function" }, { "-webkit-animation-fill-mode", "animation-fill-mode" }, { "-webkit-animation-direction", "animation-direction" },
    { "-webkit-mask", "mask" }, { "-webkit-mask-image", "mask-image" }, { "-webkit-mask-size", "mask-size" }, { "-webkit-mask-position", "mask-position" }, { "-webkit-mask-repeat", "mask-repeat" }, { "-webkit-mask-clip", "mask-clip" }, { "-webkit-mask-origin", "mask-origin" }, { "-webkit-mask-composite", "mask-composite" }, { "-webkit-background-clip", "background-clip" }, { "-webkit-background-origin", "background-origin" }, { "-webkit-background-size", "background-size" },
    { "-webkit-box-shadow", "box-shadow" }, { "-moz-box-shadow", "box-shadow" }, { "-webkit-border-radius", "border-radius" }, { "-moz-border-radius", "border-radius" }, { "-webkit-filter", "filter" }, { "-webkit-backdrop-filter", "backdrop-filter" },
    { "border-start-start-radius", "border-top-left-radius" }, { "border-start-end-radius", "border-top-right-radius" }, { "border-end-end-radius", "border-bottom-right-radius" }, { "border-end-start-radius", "border-bottom-left-radius" }, { "-webkit-clip-path", "clip-path" }
};

typedef struct Declaration { int hasVariables, isWord; enum Property property; const char *name, *value, *base; int isImportant; struct Declaration *next; } Declaration;

enum TestKind { TestPresent, TestEqual, TestWord, TestDash, TestStart, TestEnd, TestInside, TestLink, TestRoot, TestEmpty, TestNth, TestNthLast, TestAny, TestNone, TestChecked, TestDisabled, TestEnabled, TestRequired, TestReadOnly, TestScope, TestState };
typedef struct Test {
    enum TestKind kind;
    const char *name, *value;
    int step, offset, isOfType;
    struct SelectorList *list;
    struct Test *next;
} Test;
// What one element must be, and how the one before in the selector is placed to it.
typedef struct Selector { const char *name, *identity; const char **classes; int classCount; Test *tests; char relation; int generated; struct Selector *before; } Selector;    // generated: 1 before it, 2 after it
typedef struct SelectorList { Selector *selector; int weight; struct SelectorList *next; } SelectorList;
#define NEEDED_LIMIT 3
// That something around an element is of some size (@container); `known`: how it was the last time.
typedef struct Condition { const char *name, *text; const struct Condition *outer; const Node *node; double width, height; int holds; } Condition;
// @keyframes: what an animation is made of.
typedef struct Frame { double place; const Declaration *declarations; struct Frame *next; } Frame;
typedef struct Frames { const char *name; Frame *first; struct Frames *next; } Frames;
typedef struct Rule { int neededCount; uint8_t needed[NEEDED_LIMIT]; const char *key; Selector *selector; Declaration *declarations; const SheetSource *source; const struct Condition *condition; int weight, number; struct Rule *next; } Rule;      // source: NULL for the usual ones
// Which elements a change of a name can be about: the element it is of, those in it, or those after it
// and in them. Of these only the ones that have the name `key`, by which a rule is found; NULL: the ones
// that are as the last part of `selector` says.
#define REACHES_OWN 1
#define REACHES_BELOW 2
#define REACHES_BESIDE 4
typedef struct Mention { const char *name, *key; const Selector *selector; unsigned kinds; struct Mention *next; } Mention;

#define RULE_BUCKETS 4096
#define MENTION_BUCKETS 1024
static struct Sheets { // for the document whose styles are being made
    Document *document;
    double width, height, rootSize;
    const Condition *condition;     // that rules being read are under, or NULL
    const Node *subject;            // whose style is being made
    int isGenerated;                // or that of what is put into it
    Rule *rules[RULE_BUCKETS], *others, *attributes[RULE_BUCKETS];
    int hasAttributeRules;
    Mention *mentions[MENTION_BUCKETS];
    Frames *frames;                 // the last one is first
    struct Shared { const Style *around; Style *style; int count; const Declaration **declarations; } shared[256];    // styles that elements with the same rules in the same place have together
    const char *nameEmpty, *namePlace;      // what stands for these among the names: whether anything is in an element, and which one it is
    const SheetSource *source;      // that is read
    unsigned round;         // not 0: names that rules which are read now have as keys get this mark
    int hasAnyKey;          // there was one without a key among them
    int ruleCount, isUsual, isQuery;
    Pool *pool;             // where what is made now belongs
    const Node *scope;      // that a script looks in
    const char *base;       // where the sheet that is read is, or the one a declaration was in
} sheet;
static Rule **attributeBucket(const char *name, const char *value) {
    uintptr_t number = (uintptr_t)name >> 4;
    uint32_t hash = (uint32_t)(number ^ number >> 8);
    for (const unsigned char *letter = (const unsigned char *)value; *letter; letter++) hash = hash * 33 + *letter;
    return &sheet.attributes[hash % RULE_BUCKETS];
}

static void *take(size_t byteCount) { return takeFromPool(sheet.pool, byteCount); }
static Rule **bucketOf(const char *name) { uintptr_t number = (uintptr_t)name >> 4; return &sheet.rules[(number ^ number >> 8) % RULE_BUCKETS]; }

// MARK: - Going through text

// The end of a comment, a text in quotes or something in brackets that begins here, or the next character.
static const char *skipPiece(const char *from, const char *end) {
    if (from[0] == '/' && from + 1 < end && from[1] == '*') {
        for (from += 2; from + 1 < end; from++) if (from[0] == '*' && from[1] == '/') return from + 2;
        return end;
    }
    if (*from == '\\') return from + 2 < end ? from + 2 : end;
    if (*from == '"' || *from == '\'') {
        char quote = *from++;
        while (from < end && *from != quote && *from != '\n') from += *from == '\\' && from + 1 < end ? 2 : 1;
        return from < end ? from + 1 : end;
    }
    if (*from == '(' || *from == '[' || *from == '{') {
        char close = *from == '(' ? ')' : *from == '[' ? ']' : '}';
        // Without recursion: brackets of other kinds inside are counted along.
        int depth = 0;
        do {
            if (*from == '"' || *from == '\'' || *from == '\\' || (*from == '/' && from + 1 < end && from[1] == '*')) { from = skipPiece(from, end); continue; }
            if (*from == '(' || *from == '[' || *from == '{') depth++;
            if (*from == ')' || *from == ']' || *from == '}') if (--depth == 0 || (*from == '}' && close != '}')) return *from == close || depth == 0 ? from + 1 : from;
            from++;
        } while (from < end);
        return end;
    }
    return from + 1;
}

static const char *findOutside(const char *from, const char *end, const char *wanted) {
    while (from < end && !strchr(wanted, *from)) from = skipPiece(from, end);
    return from < end ? from : end;
}

static const char *skipBlanks(const char *from, const char *end) {
    while (from < end && (isBlank(*from) || (*from == '/' && from + 1 < end && from[1] == '*'))) from = skipPiece(from, end);
    return from;
}

static int isNameCharacter(char character) { return isalnum((unsigned char)character) || character == '-' || character == '_' || (character & 0x80); }

// A name with its backslashes undone.
static const char *readName(const char **from, const char *end) {
    char name[256];
    size_t length = 0;
    while (*from < end && (isNameCharacter(**from) || (**from == '\\' && *from + 1 < end)) && length + 5 < sizeof name) {
        if (**from != '\\') { name[length++] = *(*from)++; continue; }
        ++*from;
        if (!isxdigit((unsigned char)**from)) { name[length++] = *(*from)++; continue; }
        unsigned character = 0;
        for (int digits = 0; digits < 6 && *from < end && isxdigit((unsigned char)**from); digits++, ++*from) character = character * 16 + (unsigned)(isdigit((unsigned char)**from) ? **from - '0' : (**from | 32) - 'a' + 10);
        if (*from < end && isBlank(**from)) ++*from;
        Buffer written = { 0 };
        addCharacter(&written, character && character < 0x110000 ? character : 0xFFFD);
        memcpy(name + length, written.bytes, written.length);
        length += written.length;
        freeBuffer(&written);
    }
    return nameIn(sheet.document, name, length);
}

static char *smallCopy(const char *from, const char *to) {
    char *copy = take((size_t)(to - from) + 1);
    for (size_t index = 0; from + index < to; index++) copy[index] = (char)tolower((unsigned char)from[index]);
    return copy;
}

// MARK: - Selectors

static SelectorList *readSelectors(const char *from, const char *end);

static void readNth(Test *test, const char *from, const char *end) {
    char *text = smallCopy(from, end), *place = text;
    while (isBlank(*place)) place++;
    if (strncmp(place, "odd", 3) == 0) { test->step = 2; test->offset = 1; return; }
    if (strncmp(place, "even", 4) == 0) { test->step = 2; return; }
    char *letter = strchr(place, 'n');
    if (!letter) { test->offset = atoi(place); return; }
    test->step = *place == 'n' ? 1 : *place == '-' && place[1] == 'n' ? -1 : *place == '+' && place[1] == 'n' ? 1 : atoi(place);
    for (letter++; isBlank(*letter); letter++) {}
    int isNegative = *letter == '-';
    if (*letter == '+' || *letter == '-') letter++;
    while (isBlank(*letter)) letter++;
    test->offset = isNegative ? -atoi(letter) : atoi(letter);
}

static Test *addTest(Selector *selector, enum TestKind kind) {
    Test *test = take(sizeof *test);
    test->kind = kind;
    test->next = selector->tests;
    selector->tests = test;
    return test;
}

// After a colon. 0 if it is something that is not known, a part no element is, or what none is
// for long, as under the pointer.
static int readPseudo(Selector *selector, const char **from, const char *end, int *weight) {
    int isPart = *from < end && **from == ':';
    *from += isPart;
    const char *name = readName(from, end), *inside = *from, *close = *from;
    if (*from < end && **from == '(') { *from = skipPiece(*from, end); inside++; close = *from - 1; }
    if (isAmong(name, "before after")) { selector->generated = *name == 'b' ? 1 : 2; *weight += 1; return 1; }
    if (isPart) return 0;
    *weight += 0x100;
    if (isAmong(name, "link any-link")) addTest(selector, TestLink);
    else if (isAmong(name, "root")) addTest(selector, TestRoot);
    else if (isAmong(name, "empty")) addTest(selector, TestEmpty);
    else if (isAmong(name, "scope")) addTest(selector, TestScope);
    else if (isAmong(name, "hover active focus focus-visible focus-within")) { // told apart by their names
        Test *test = addTest(selector, TestState);
        test->name = nameIn(sheet.document, *name == 'h' ? ":hover" : *name == 'a' ? ":active" : name[5] == 0 ? ":focus" : name[6] == 'v' ? ":focus-visible" : ":focus-within", *name == 'h' ? 6 : *name == 'a' ? 7 : name[5] == 0 ? 6 : name[6] == 'v' ? 14 : 13);
        nameOf(test->name)->isAsked = 1;
    }
    else if (isAmong(name, "checked")) { addTest(selector, TestChecked); if (!sheet.isUsual && !sheet.isQuery) sheet.document->hasCheckRules = 1; }
    else if (isAmong(name, "disabled")) addTest(selector, TestDisabled);
    else if (isAmong(name, "enabled")) addTest(selector, TestEnabled);
    else if (isAmong(name, "required")) addTest(selector, TestRequired);
    else if (isAmong(name, "read-only")) addTest(selector, TestReadOnly);
    else if (isAmong(name, "first-child first-of-type")) { Test *test = addTest(selector, TestNth); test->offset = 1; test->isOfType = strcmp(name, "first-of-type") == 0; }
    else if (isAmong(name, "last-child last-of-type")) { Test *test = addTest(selector, TestNthLast); test->offset = 1; test->isOfType = strcmp(name, "last-of-type") == 0; }
    else if (isAmong(name, "only-child only-of-type")) {
        for (int index = 0; index < 2; index++) { Test *test = addTest(selector, index ? TestNth : TestNthLast); test->offset = 1; test->isOfType = strcmp(name, "only-of-type") == 0; }
    }
    else if (isAmong(name, "nth-child nth-of-type")) { Test *test = addTest(selector, TestNth); test->isOfType = strcmp(name, "nth-of-type") == 0; readNth(test, inside, close); }
    else if (isAmong(name, "nth-last-child nth-last-of-type")) { Test *test = addTest(selector, TestNthLast); test->isOfType = strcmp(name, "nth-last-of-type") == 0; readNth(test, inside, close); }
    else if (isAmong(name, "not is where matches")) {
        Test *test = addTest(selector, strcmp(name, "not") == 0 ? TestNone : TestAny);
        int most = 0;
        test->list = readSelectors(inside, close);
        for (SelectorList *one = test->list; one; one = one->next) if (one->weight > most) most = one->weight;
        *weight += (strcmp(name, "where") == 0 ? 0 : most) - 0x100;
    }
    else return 0;
    return 1;
}

static int readAttributeTest(Selector *selector, const char *from, const char *end) {
    from = skipBlanks(from, end);
    const char *start = from;
    while (from < end && isNameCharacter(*from)) from++;
    if (from == start) return 0;
    char *name = smallCopy(start, from);
    Test *test = addTest(selector, TestPresent);
    test->name = nameIn(sheet.document, name, strlen(name));
    if (!sheet.isQuery) nameOf(test->name)->isAsked = 1;
    from = skipBlanks(from, end);
    if (from == end) return 1;
    static const char marks[] = "=~|^$*";
    const char *mark = strchr(marks, *from);
    if (!mark) return 0;
    test->kind = (enum TestKind)(TestEqual + (mark - marks));
    from += *from == '=' ? 1 : 2;
    if (from > end) return 0;
    from = skipBlanks(from, end);
    const char *to = end;
    if (from < end && (*from == '"' || *from == '\'')) { to = skipPiece(from, end) - 1; from++; }
    else { to = from; while (to < end && !isBlank(*to)) to++; }
    test->value = to > from ? copyToPool(sheet.pool, from, (size_t)(to - from)) : "";
    return 1;
}

// One selector, up to a comma; NULL if there is something in it that is not known.
static Selector *readSelector(const char *from, const char *end, int *weight) {
    Selector *before = NULL;
    char relation = 0;
    *weight = 0;
    for (from = skipBlanks(from, end); from < end;) {
        const char *classes[32], *start = from;
        Selector *selector = take(sizeof *selector);
        selector->before = before;
        selector->relation = relation;
        if (*from == '*') from++;
        else if (isNameCharacter(*from) || *from == '\\') {
            const char *name = readName(&from, end);
            char *small = smallCopy(name, name + strlen(name));
            selector->name = nameIn(sheet.document, small, strlen(small));
            *weight += 1;
        }
        while (from < end && strchr("#.:[", *from)) {
            char kind = *from++;
            if (kind == '#') { selector->identity = readName(&from, end); *weight += 0x10000; }
            else if (kind == '.') { if (selector->classCount == 32) return NULL; classes[selector->classCount++] = readName(&from, end); *weight += 0x100; }
            else if (kind == ':') { if (!readPseudo(selector, &from, end, weight)) return NULL; }
            else {
                const char *close = skipPiece(from - 1, end) - 1;
                if (!readAttributeTest(selector, from, close)) return NULL;
                *weight += 0x100;
                from = close + 1;
            }
        }
        if (from == start) return NULL;
        if (selector->classCount) selector->classes = memcpy(take((size_t)selector->classCount * sizeof *classes), classes, (size_t)selector->classCount * sizeof *classes);
        before = selector;
        const char *next = skipBlanks(from, end);
        if (next == end) break;
        relation = ' ';
        if (strchr(">+~", *next)) { relation = *next; next = skipBlanks(next + 1, end); if (next == end) return NULL; }
        else if (next == from) return NULL;
        from = next;
    }
    return before;
}

// Without those that cannot be read. CSS would drop the whole rule for one of them, but the
// others are still what was meant.
static SelectorList *readSelectors(const char *from, const char *end) {
    SelectorList *list = NULL;
    while (from < end) {
        const char *comma = findOutside(from, end, ",");
        int weight;
        Selector *selector = readSelector(from, comma, &weight);
        if (selector) {
            SelectorList *one = take(sizeof *one);
            one->selector = selector;
            one->weight = weight;
            one->next = list;
            list = one;
        }
        from = comma + 1;
    }
    return list;
}

static int matches(const Node *node, const Selector *selector);

static int placeAmong(const Node *node, int fromEnd, int isOfType) {
    int place = 1;
    for (const Node *other = fromEnd ? node->next : node->previous; other; other = fromEnd ? other->next : other->previous)
        if (other->kind == NodeElement && (!isOfType || other->name == node->name)) place++;
    return place;
}

static int isInState(const Node *node, const char *state) {
    const Document *document = sheet.document;
    const Node *thing = state[1] == 'h' ? document->hovered : state[1] == 'a' ? document->pressed : document->focused;
    if (state[1] == 'f' && state[6] != '-') return node == thing;
    if (state[1] == 'f' && state[7] == 'v') return node == thing && document->showsFocus;
    while (thing && thing != node) thing = thing->parent;
    return thing != NULL;
}

static int passes(const Node *node, const Test *test) {
    if (test->kind <= TestInside) {
        const char *value = attributeOf(node, test->name), *wanted = test->value;
        if (!value) return 0;
        if (test->kind == TestPresent) return 1;
        size_t length = strlen(value), wantedLength = strlen(wanted);
        switch (test->kind) {
        case TestEqual: return strcmp(value, wanted) == 0 || (strcmp(test->name, "type") == 0 && isSameWord(value, wanted));
        case TestWord:
            for (const char *place = value; wantedLength && (place = strstr(place, wanted)); place++)
                if ((place == value || isBlank(place[-1])) && (!place[wantedLength] || isBlank(place[wantedLength]))) return 1;
            return 0;
        case TestDash: return strncmp(value, wanted, wantedLength) == 0 && (!value[wantedLength] || value[wantedLength] == '-');
        case TestStart: return wantedLength && strncmp(value, wanted, wantedLength) == 0;
        case TestEnd: return wantedLength && length >= wantedLength && strcmp(value + length - wantedLength, wanted) == 0;
        default: return wantedLength && strstr(value, wanted) != NULL;
        }
    }
    switch (test->kind) {
    case TestState: return isInState(node, test->name);
    case TestScope: return sheet.scope ? node == sheet.scope : !node->parent;
    case TestLink: return strcmp(node->name, "a") == 0 && attributeOf(node, "href");
    case TestRoot: return !node->parent;
    case TestEmpty: for (const Node *child = node->first; child; child = child->next) if (!child->comment) return 0; return 1;
    case TestChecked: return node->control && node->control->isOn;
    case TestDisabled: return node->control ? isDisabled(node) : attributeOf(node, "disabled") != NULL;
    case TestEnabled: return node->control && !isDisabled(node);
    case TestRequired: return node->control && attributeOf(node, "required");
    case TestReadOnly: return !node->control || !isTyped(node->control) || attributeOf(node, "readonly");
    case TestNth: case TestNthLast: {
        int past = placeAmong(node, test->kind == TestNthLast, test->isOfType) - test->offset;
        return test->step ? past % test->step == 0 && past / test->step >= 0 : past == 0;
    }
    case TestAny: case TestNone:
        for (const SelectorList *one = test->list; one; one = one->next) if (matches(node, one->selector)) return test->kind == TestAny;
        return test->kind == TestNone;
    default: return 0;
    }
}

static int matchesAlone(const Node *node, const Selector *selector) {
    if ((selector->name && node->name != selector->name && !(node->isSvg && isSameWord(node->name, selector->name))) || (selector->identity && node->identity != selector->identity)) return 0;
    for (int index = 0; index < selector->classCount; index++) {
        int found = 0;
        while (found < node->classCount && node->classes[found] != selector->classes[index]) found++;
        if (found == node->classCount) return 0;
    }
    for (const Test *test = selector->tests; test; test = test->next) if (!passes(node, test)) return 0;
    return 1;
}

static int matches(const Node *node, const Selector *selector) {
    if (!matchesAlone(node, selector)) return 0;
    if (!selector->before) return 1;
    int isBeside = selector->relation == '+' || selector->relation == '~';
    for (const Node *other = isBeside ? node->previous : node->parent; other; other = isBeside ? other->previous : other->parent) {
        if (other->kind != NodeElement) continue;
        if (matches(other, selector->before)) return 1;
        if (selector->relation == '>' || selector->relation == '+') return 0;
    }
    return 0;
}

// MARK: - Numbers and lengths

static int choose(const char *word, const char *const *choices, int count, int usual) {
    for (int index = 0; index < count; index++) if (choices[index] && strcmp(word, choices[index]) == 0) return index;
    return usual;
}
#define CHOOSE(word, usual, ...) choose(word, (const char *const[]){ __VA_ARGS__ }, (int)(sizeof (const char *const[]){ __VA_ARGS__ } / sizeof(char *)), (int)(usual))

typedef struct { const char *place; double fontSize; int isBroken; } Sum;

static const Node *containerOf(const Node *node, int isGenerated, const char *name);
static double zoomNow = 1;          // of the element whose style is being made
static double unitPixels(const char *unit, double fontSize) {
    static const struct { const char *name; double pixels; } absolute[] = { { "px", 1 }, { "pt", 4.0 / 3 }, { "pc", 16 }, { "in", 96 }, { "cm", 96 / 2.54 }, { "mm", 96 / 25.4 } };
    for (int index = 0; index < 6; index++) if (strcmp(unit, absolute[index].name) == 0) return absolute[index].pixels * zoomNow;
    if (strcmp(unit, "em") == 0) return fontSize;
    if (strcmp(unit, "rem") == 0) return sheet.rootSize * zoomNow;
    if (isAmong(unit, "ex ch")) return fontSize / 2;
    if (isAmong(unit, "vw svw lvw dvw vi")) return sheet.width / 100 * zoomNow;
    if (isAmong(unit, "cqw cqi cqh cqb cqmin cqmax")) {
        const Node *container = containerOf(sheet.subject, sheet.isGenerated, NULL);
        double across = container && container->roomWidth > 0 ? container->roomWidth : sheet.width, down = container && container->roomHeight > 0 ? container->roomHeight : sheet.height;
        sheet.document->hasContainers = 1;
        return (unit[2] == 'w' || unit[2] == 'i' ? across : unit[2] == 'h' || unit[2] == 'b' ? down : (unit[3] == 'i') == (across < down) ? across : down) / 100;
    }
    if (isAmong(unit, "vh svh lvh dvh vb")) return sheet.height / 100 * zoomNow;
    if (strcmp(unit, "vmin") == 0) return (sheet.width < sheet.height ? sheet.width : sheet.height) / 100 * zoomNow;
    if (strcmp(unit, "vmax") == 0) return (sheet.width > sheet.height ? sheet.width : sheet.height) / 100 * zoomNow;
    return 0;
}

typedef struct { double number, pixels, percent; } Amount;      // a plain number, or a length
static Amount readSum(Sum *sum, int depth);

static void passBlanks(Sum *sum) { while (isBlank(*sum->place)) sum->place++; }

static Amount readValue(Sum *sum, int depth) {
    Amount amount = { 0 };
    char *end;
    passBlanks(sum);
    if (depth > 32) { sum->isBroken = 1; return amount; }
    if (*sum->place == '(') {
        sum->place++;
        amount = readSum(sum, depth + 1);
        passBlanks(sum);
        if (*sum->place == ')') sum->place++; else sum->isBroken = 1;
        return amount;
    }
    if (isalpha((unsigned char)*sum->place) || (*sum->place == '-' && isalpha((unsigned char)sum->place[1]))) {
        size_t length = strcspn(sum->place, "( )");
        int isCalc = strncmp(sum->place, "calc(", 5) == 0, isLeast = strncmp(sum->place, "min(", 4) == 0, isMost = strncmp(sum->place, "max(", 4) == 0, isClamp = strncmp(sum->place, "clamp(", 6) == 0;
        if (!isCalc && !isLeast && !isMost && !isClamp) { sum->isBroken = 1; return amount; }
        sum->place += length + 1;
        for (int index = 0;; index++) {
            Amount next = readSum(sum, depth + 1);
            // Which is larger can depend on the room there is; the window's width stands for it.
            double size = amount.number + amount.pixels + amount.percent * sheet.width / 100, nextSize = next.number + next.pixels + next.percent * sheet.width / 100;
            if (index == 0 || (isLeast && nextSize < size) || (isMost && nextSize > size) || (isClamp && (index == 1 ? nextSize > size : nextSize < size))) amount = next;
            passBlanks(sum);
            if (*sum->place != ',') break;
            sum->place++;
        }
        if (*sum->place == ')') sum->place++; else sum->isBroken = 1;
        return amount;
    }
    amount.number = strtod(sum->place, &end);
    if (end == sum->place) { sum->isBroken = 1; return amount; }
    sum->place = end;
    if (*end == '%') { amount.percent = amount.number; amount.number = 0; sum->place++; return amount; }
    if (isalpha((unsigned char)*end)) {
        char unit[8];
        size_t length = 0;
        while (isalpha((unsigned char)end[length]) && length < 7) { unit[length] = end[length]; length++; }
        unit[length] = 0;
        double pixels = unitPixels(unit, sum->fontSize);
        if (pixels == 0 && sheet.width > 0 && sheet.height > 0 && sum->fontSize > 0) sum->isBroken = 1;
        amount.pixels = amount.number * pixels;
        amount.number = 0;
        sum->place += length;
    }
    return amount;
}

static Amount readProduct(Sum *sum, int depth) {
    Amount amount = readValue(sum, depth);
    for (;;) {
        passBlanks(sum);
        char operation = *sum->place;
        if (sum->isBroken || (operation != '*' && operation != '/')) return amount;
        sum->place++;
        Amount other = readValue(sum, depth);
        if (operation == '/') { if (other.number == 0) sum->isBroken = 1; else other.number = 1 / other.number; }
        else if (other.number == 0 && (other.pixels != 0 || other.percent != 0)) { Amount swap = amount; amount = other; other = swap; }
        amount.number *= other.number; amount.pixels *= other.number; amount.percent *= other.number;
    }
}

static Amount readSum(Sum *sum, int depth) {
    Amount amount = readProduct(sum, depth);
    for (;;) {
        passBlanks(sum);
        char operation = *sum->place;
        if (sum->isBroken || (operation != '+' && operation != '-')) return amount;
        sum->place++;
        Amount other = readProduct(sum, depth);
        double sign = operation == '+' ? 1 : -1;
        amount.number += sign * other.number; amount.pixels += sign * other.pixels; amount.percent += sign * other.percent;
    }
}

static int readAmount(const char *text, double fontSize, Amount *amount) {
    Sum sum = { text, fontSize, 0 };
    *amount = readValue(&sum, 0);
    passBlanks(&sum);
    return !sum.isBroken && !*sum.place;
}

static int readLength(const char *text, double fontSize, Length *length) {
    Amount amount;
    if (isAmong(text, "auto none normal stretch")) { *length = (Length){ 0, 0, 1 }; return 1; }
    int content = CHOOSE(text, -1, "max-content", "min-content", "fit-content", "-webkit-max-content", "-webkit-min-content", "-webkit-fit-content");
    if (content >= 0) { *length = (Length){ 0, 0, AUTO_MOST + content % 3 }; return 1; }
    if (!readAmount(text, fontSize, &amount) || amount.number != 0) return 0;
    *length = (Length){ amount.pixels, amount.percent, 0 };
    return 1;
}

double pixelsOf(Length length, double whole) { return length.isAuto ? 0 : length.pixels + length.percent * whole / 100; }

// MARK: - Colors

static double colorPart(const char **from, double whole) {
    while (isBlank(**from) || **from == ',' || **from == '/') ++*from;
    char *end;
    double part = strtod(*from, &end);
    if (end == *from) { *from += strcspn(*from, " ,/)"); return 0; }
    *from = end;
    if (**from == '%') { ++*from; part = part * whole / 100; }
    while (isalpha((unsigned char)**from)) ++*from;     // deg
    return part;
}

static uint32_t colorByte(double value) { return value <= 0 ? 0 : value >= 255 ? 255 : (uint32_t)(value + 0.5); }
static uint32_t colorFrom(double red, double green, double blue, double alpha) { return colorByte(alpha * 255) << 24 | colorByte(red) << 16 | colorByte(green) << 8 | colorByte(blue); }

static double hueByte(double low, double high, double hue) {
    hue = fmod(fmod(hue, 360) + 360, 360);
    double part = hue < 60 ? hue / 60 : hue < 180 ? 1 : hue < 240 ? (240 - hue) / 60 : 0;
    return (low + (high - low) * part) * 255;
}

static double lightByte(double linear) { return 255 * (linear <= 0.0031308 ? 12.92 * linear : 1.055 * pow(linear, 1 / 2.4) - 0.055); }

int readColor(const char *text, uint32_t *color) {
    if (*text == '#') {
        size_t length = strspn(++text, "0123456789abcdefABCDEF");
        if (text[length] || (length != 3 && length != 4 && length != 6 && length != 8)) return 0;
        uint32_t digits = (uint32_t)strtoul(text, NULL, 16), wide = 0;
        if (length <= 4) {
            for (size_t index = 0; index < length; index++) wide |= (digits >> index * 4 & 15) * 17 << index * 8;
            digits = wide;
        }
        *color = length == 3 || length == 6 ? 0xFF000000 | digits : digits >> 8 | digits << 24;
        return 1;
    }
    if (isSameWord(text, "transparent")) { *color = 0; return 1; }
    if (strncmp(text, "light-dark(", 11) == 0) { // pages are light here
        char light[64];
        const char *from = skipBlanks(text + 11, text + strlen(text)), *comma = findOutside(from, text + strlen(text), ",");
        size_t length = (size_t)(comma - from);
        while (length && isBlank(from[length - 1])) length--;
        if (length >= sizeof light || strncmp(from, "light-dark(", 11) == 0) return 0;
        memcpy(light, from, length);
        light[length] = 0;
        return readColor(light, color);
    }
    int isRed = strncmp(text, "rgb", 3) == 0, isHue = strncmp(text, "hsl", 3) == 0, isLab = strncmp(text, "oklab(", 6) == 0, isLch = strncmp(text, "oklch(", 6) == 0;
    const char *place = strchr(text, '(');
    if (place && (isRed || isHue || isLab || isLch)) {
        place++;
        double first = colorPart(&place, isRed ? 255 : isHue ? 360 : 1), second = colorPart(&place, isRed ? 255 : isHue ? 1 : 0.4), third = colorPart(&place, isRed ? 255 : isHue ? 1 : 0.4), alpha = 1;
        while (isBlank(*place) || *place == ',' || *place == '/') place++;
        if (*place && *place != ')') alpha = colorPart(&place, 1);
        if (isRed) *color = colorFrom(first, second, third, alpha);
        else if (isHue) {
            double wide = second * (third < 0.5 ? third : 1 - third);
            *color = colorFrom(hueByte(third - wide, third + wide, first + 120), hueByte(third - wide, third + wide, first), hueByte(third - wide, third + wide, first - 120), alpha);
        } else {
            double a = isLch ? second * cos(third * M_PI / 180) : second, b = isLch ? second * sin(third * M_PI / 180) : third;
            double l = first + 0.3963377774 * a + 0.2158037573 * b, m = first - 0.1055613458 * a - 0.0638541728 * b, s = first - 0.0894841775 * a - 1.2914855480 * b;
            l = l * l * l; m = m * m * m; s = s * s * s;
            *color = colorFrom(lightByte(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s), lightByte(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s), lightByte(-0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s), alpha);
        }
        return 1;
    }
    for (size_t index = 0; index < sizeof namedColors / sizeof namedColors[0]; index++) if ((text[0] | 32) == namedColors[index].name[0] && isSameWord(text, namedColors[index].name)) { *color = 0xFF000000 | namedColors[index].color; return 1; }
    return 0;
}

// MARK: - What a declaration does to a style

#define WORD_LIMIT 16
// The parts of a value between its spaces; how many.
static int splitWords(const char *value, char *words[WORD_LIMIT], int splitsSlashes) {
    const char *end = value + strlen(value);
    int count = 0;
    while (count < WORD_LIMIT) {
        while (value < end && (isBlank(*value) || (splitsSlashes && *value == '/'))) value++;
        if (value == end) break;
        const char *from = value;
        while (value < end && !isBlank(*value) && !(splitsSlashes && *value == '/')) {
            value = skipPiece(value, end);
            if (value[-1] == ')' && strncmp(from, "url(", 4) == 0) break;    // the next may follow without a space
        }
        words[count++] = copyToPool(sheet.pool, from, (size_t)(value - from));
    }
    return count;
}


static void setSides(Length *sides, const char *value, double fontSize) {
    char *words[WORD_LIMIT];
    Length lengths[4];
    int count = splitWords(value, words, 0);
    if (count < 1 || count > 4) return;
    for (int index = 0; index < count; index++) if (!readLength(words[index], fontSize, &lengths[index])) return;
    for (int side = 0; side < 4; side++) sides[side] = lengths[side < count ? side : side == SideLeft && count > 1 ? 1 : side == SideBottom || count == 1 ? 0 : 1];
}

static void setTwoSides(Length *sides, int first, int second, const char *value, double fontSize) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    if (count < 1 || count > 2) return;
    readLength(words[0], fontSize, &sides[first]);
    readLength(words[count - 1], fontSize, &sides[second]);
}

static int readEdgeWidth(const char *word, double fontSize, double *width) {
    Length length;
    if (isAmong(word, "thin medium thick")) { *width = (*word == 'm' ? 3 : word[3] == 'n' ? 1 : 5) * zoomNow; return 1; }
    if (strcmp(word, "auto") == 0 || strcmp(word, "none") == 0 || !readLength(word, fontSize, &length)) return 0;
    *width = length.pixels;
    return 1;
}

static void setEdgeWord(Edge *edge, const char *word, double fontSize) {
    if (isAmong(word, "none hidden")) edge->isShown = 0;
    else if (isAmong(word, "solid dashed dotted double groove ridge inset outset auto")) { edge->isShown = 1; edge->line = (enum LineKind)CHOOSE(word, LineSolid, "solid", "dashed", "dotted", "double", "groove", "ridge", "inset", "outset"); }
    else if (isSameWord(word, "currentcolor")) edge->hasColor = 0;
    else if (readColor(word, &edge->color)) edge->hasColor = 1;
    else readEdgeWidth(word, fontSize, &edge->width);
}

static void setEdges(Edge *edges, int count, const char *value, double fontSize) {
    char *words[WORD_LIMIT];
    int wordCount = splitWords(value, words, 0);
    Edge edge = { 3 * zoomNow, 0, 0, 0, LineSolid };
    for (int word = 0; word < wordCount; word++) setEdgeWord(&edge, words[word], fontSize);
    for (int index = 0; index < count; index++) edges[index] = edge;
}

static void setEdgeWords(Edge *edges, const char *value, double fontSize) { // one thing of up to four sides
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    if (count < 1 || count > 4) return;
    for (int side = 0; side < 4; side++) setEdgeWord(&edges[side], words[side < count ? side : side == SideLeft && count > 1 ? 1 : side == SideBottom || count == 1 ? 0 : 1], fontSize);
}

static int readFontSize(const char *text, double around, double *size) {
    static const char *const names[] = { "xx-small", "x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large" };
    static const double sizes[] = { 9, 10, 13, 16, 18, 24, 32, 48 };
    Length length;
    int name = choose(text, names, 8, -1);
    if (name >= 0) *size = sizes[name] * zoomNow;
    else if (isAmong(text, "smaller larger")) *size = *text == 's' ? around / 1.2 : around * 1.2;
    else if (readLength(text, around, &length) && !length.isAuto) *size = pixelsOf(length, around);
    else return 0;
    if (*size < 0) *size = 0;
    if (*size > 400) *size = 400;
    return 1;
}

static int weightFor(const char *word, int around) {
    if (isAmong(word, "bolder")) return around < 350 ? 400 : around < 550 ? 700 : 900;
    if (isAmong(word, "lighter")) return around < 550 ? 100 : around < 750 ? 400 : 700;
    double weight = isAmong(word, "bold") ? 700 : isAmong(word, "normal") ? 400 : strtod(word, NULL);
    return weight >= 1 && weight <= 1000 ? (int)weight : around;
}

// Programs' text is usually a little smaller, unless its size or another family is said too.
static void setFamily(FontChoice *font, const char *value) {
    int isSmall = isSameWord(value, "monospace");
    font->family = familyNumber(value);
    if (isSmall == ((font->scale & FONT_SMALL) != 0)) return;
    font->scale ^= FONT_SMALL;
    if (!(font->scale & FONT_EXACT)) font->size *= isSmall ? 13.0 / 16 : 16.0 / 13;
}

static void setFontSize(FontChoice *font, const char *value, const FontChoice *around) {
    double whole = around->scale & FONT_SMALL && !(around->scale & FONT_EXACT) && !(font->scale & FONT_SMALL) ? around->size * 16 / 13 : around->size;
    if (!readFontSize(value, whole, &font->size)) return;
    int isNamed = isAmong(value, "xx-small x-small small medium large x-large xx-large xxx-large"), isPart = isAmong(value, "smaller larger") || strchr(value, '%') || (strstr(value, "em") && !strstr(value, "rem"));
    font->scale = isNamed ? font->scale & ~1u : isPart ? (font->scale & ~1u) | (around->scale & 1) : font->scale | 1;
    if (isNamed && font->scale & FONT_SMALL) font->size *= 13.0 / 16;
}

static void setLineHeight(Length *height, const char *text, double fontSize) {
    Amount amount;
    if (strcmp(text, "normal") == 0) *height = (Length){ 0, 0, 1 };
    else if (readAmount(text, fontSize, &amount)) *height = amount.number != 0 ? (Length){ 0, amount.number * 100, 0 } : (Length){ amount.pixels + amount.percent * fontSize / 100, 0, 0 };
}

static void setFont(Style *style, const char *value, const FontChoice *around) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 1), index = 0;
    FontChoice font = { style->font.size, 400, 0, 0, 0 };
    if (count == 1 && isAmong(words[0], "caption icon menu message-box small-caption status-bar")) { style->font = (FontChoice){ 13, 400, 0, FAMILY_SYSTEM, FONT_EXACT }; return; }
    for (; index < count; index++) {
        if (isAmong(words[index], "italic oblique")) font.isItalic = 1;
        else if (isAmong(words[index], "bold bolder lighter") || (isdigit((unsigned char)words[index][0]) && strspn(words[index], "0123456789") == strlen(words[index]) && strlen(words[index]) >= 3)) font.weight = weightFor(words[index], 400);
        else if (readFontSize(words[index], around->size, &font.size)) { setFontSize(&font, words[index], around); break; }
    }
    if (index == count) return;
    style->lineHeight = (Length){ 0, 0, 1 };
    const char *size = strstr(value, words[index]), *rest = size ? size + strlen(words[index]) : value + strlen(value);
    while (isBlank(*rest)) rest++;
    if (*rest == '/') { rest++; while (isBlank(*rest)) rest++; if (index + 1 < count) { setLineHeight(&style->lineHeight, words[++index], font.size); rest += strlen(words[index]); while (isBlank(*rest)) rest++; } }
    if (*rest) setFamily(&font, rest);
    style->font = font;
}

static void setDecoration(Style *style, const char *value, int isWhole) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    if (isWhole) { style->ruling = (Ruling){ 0 }; style->decoration = 0; }
    style->hasOwnLines = 1;
    for (int index = 0; index < count; index++) {
        Length length;
        int line = CHOOSE(words[index], -1, "solid", "dashed", "dotted", "double", "wavy");
        if (strcmp(words[index], "none") == 0) style->decoration = 0;
        else if (strcmp(words[index], "underline") == 0) style->decoration |= DECORATION_UNDER;
        else if (strcmp(words[index], "line-through") == 0) style->decoration |= DECORATION_THROUGH;
        else if (strcmp(words[index], "overline") == 0) style->decoration |= DECORATION_OVER;
        else if (line >= 0) style->ruling.line = line == 4 ? LineWavy : (enum LineKind)line;
        else if (readColor(words[index], &style->ruling.color)) style->ruling.hasColor = 1;
        else if (readLength(words[index], style->font.size, &length) && !length.isAuto) { style->ruling.hasThickness = 1; style->ruling.thickness = pixelsOf(length, style->font.size); }
    }
}

static int readWholeAngle(const char *text, double *angle) { // also more than once around
    char *end;
    double value = strtod(text, &end);
    if (end == text) return 0;
    if (strcmp(end, "turn") == 0) value *= 360;
    else if (strcmp(end, "rad") == 0) value *= 180 / M_PI;
    else if (strcmp(end, "grad") == 0) value *= 0.9;
    else if (strcmp(end, "deg") != 0) return 0;
    *angle = value;
    return 1;
}
static int readAngle(const char *text, double *angle) {
    if (!readWholeAngle(text, angle)) return 0;
    *angle = fmod(fmod(*angle, 360) + 360, 360);
    return 1;
}

static void setPlace(Length place[2], char *const *words, int count, double fontSize);
static int isAngle(const char *word) { size_t length = strlen(word); return length > 3 && (strcmp(word + length - 3, "deg") == 0 || strcmp(word + length - 3, "rad") == 0 || strcmp(word + length - 4 + (length < 4), "turn") == 0); }

// linear-, radial- and conic-gradient(...); NULL if it is not one, or cannot be read.
static const Gradient *readGradient(const char *word, double fontSize) {
    const char *open = strstr(word, "gradient(");
    if (!open) return NULL;
    Gradient *gradient = take(sizeof *gradient);
    #define SAYS(name) (strstr(word, name) != NULL && strstr(word, name) < open)
    gradient->kind = SAYS("radial") ? GradientRound : SAYS("conic") ? GradientTurning : GradientLine;
    gradient->isRepeated = SAYS("repeating");
    #undef SAYS
    gradient->angle = gradient->kind == GradientTurning ? 0 : 180;
    gradient->center[0] = gradient->center[1] = (Length){ 0, 50, 0 };
    const char *from = strchr(open, '(') + 1, *end = from + strlen(from);
    if (end > from && end[-1] == ')') end--;
    int isOld = strncmp(word, "-webkit-", 8) == 0;
    for (int isFirst = 1; from < end; isFirst = 0) {
        const char *comma = findOutside(from, end, ",");
        char *words[WORD_LIMIT];
        uint32_t color;
        int count = splitWords(copyToPool(sheet.pool, from, (size_t)(comma - from)), words, 0), at = 0;
        from = comma + 1;
        if (!count) continue;
        while (at < count && !readColor(words[at], &color)) at++;
        if (at == count) { // the direction, or the shape; or only a place, which hints at the middle of two colors
            Length place;
            if (!isFirst) {
                if (gradient->count && gradient->count < STOP_LIMIT && readLength(words[0], fontSize, &place) && !place.isAuto) { gradient->stops[gradient->count].color = 0x01000000; gradient->stops[gradient->count++].place = place; }
                continue;
            }
            int about = 0;
            while (about < count && strcmp(words[about], "at") != 0) about++;
            if (about < count) setPlace(gradient->center, words + about + 1, count - about - 1, fontSize);
            if (gradient->kind == GradientTurning) { if (about > 1 && strcmp(words[0], "from") == 0) readAngle(words[1], &gradient->angle); continue; }
            if (gradient->kind == GradientRound) {
                int lengths = 0;
                for (int index = 0; index < about; index++) {
                    if (strcmp(words[index], "circle") == 0) gradient->isCircle = 1;
                    else if (isAmong(words[index], "closest-side farthest-side closest-corner farthest-corner contain cover")) gradient->extent = (enum GradientExtent)CHOOSE(words[index], 0, "farthest-corner", "closest-side", "farthest-side", "closest-corner", "contain");
                    else if (lengths < 2 && readLength(words[index], fontSize, &place) && !place.isAuto) gradient->reach[lengths++] = place;
                }
                if ((int)gradient->extent == 4) gradient->extent = ExtentClosestSide;
                if (lengths) { gradient->hasReach = 1; if (lengths == 1) gradient->isCircle = 1; }
                continue;
            }
            if (readAngle(words[0], &gradient->angle)) { if (isOld) gradient->angle = fmod(450 - gradient->angle, 360); else gradient->angle = fmod(fmod(gradient->angle, 360) + 360, 360); continue; }
            int isUp = 0, isRight = 0, isDown = 0, isLeft = 0;
            for (int index = 0; index < count; index++) { isUp |= strcmp(words[index], "top") == 0; isRight |= strcmp(words[index], "right") == 0; isDown |= strcmp(words[index], "bottom") == 0; isLeft |= strcmp(words[index], "left") == 0; }
            if (isOld) { int swap = isUp; isUp = isDown; isDown = swap; swap = isLeft; isLeft = isRight; isRight = swap; }     // where it came from
            gradient->angle = isUp && isRight ? -1 : isDown && isRight ? -2 : isDown && isLeft ? -3 : isUp && isLeft ? -4 : isUp ? 0 : isRight ? 90 : isLeft ? 270 : 180;
            continue;
        }
        int places = 0;
        for (int index = 0; index < count && gradient->count < STOP_LIMIT; index++) {
            Length place;
            double turn;
            if (index == at) continue;
            if (gradient->kind == GradientTurning && isAngle(words[index]) && readAngle(words[index], &turn)) place = (Length){ 0, turn / 3.6, 0 };
            else if (strcmp(words[index], "0") == 0) place = (Length){ 0, 0, 0 };
            else if (!readLength(words[index], fontSize, &place) || place.isAuto) continue;
            gradient->stops[gradient->count].color = color;
            gradient->stops[gradient->count++].place = place;
            places++;
        }
        if (!places && gradient->count < STOP_LIMIT) { gradient->stops[gradient->count].color = color; gradient->stops[gradient->count++].place = (Length){ 0, 0, 1 }; }
    }
    // Where only the middle of two colors was said there is the color between them.
    for (int index = 1; index + 1 < gradient->count; index++) if (gradient->stops[index].color == 0x01000000) {
        uint32_t left = gradient->stops[index - 1].color, right = gradient->stops[index + 1].color;
        gradient->stops[index].color = ((left >> 1) & 0x7F7F7F7F) + ((right >> 1) & 0x7F7F7F7F);
    }
    return gradient->count ? gradient : NULL;
}

// The address in url(...); NULL if it is something else.
static const char *addressIn(const char *word) {
    if (strncmp(word, "url(", 4) != 0) return NULL;
    const char *from = word + 4, *to = from + strlen(from);
    if (to > from && to[-1] == ')') to--;
    while (from < to && isBlank(*from)) from++;
    while (to > from && isBlank(to[-1])) to--;
    if (to - from >= 2 && (*from == '"' || *from == '\'') && to[-1] == *from) { from++; to--; }
    return to > from ? copyToPool(sheet.pool, from, (size_t)(to - from)) : NULL;
}

// Where something is in the room it has: "center", "right 10px top", "20% 5px".
static void setPlace(Length place[2], char *const *words, int count, double fontSize) {
    int isSet[2] = { 0, 0 }, axis = -1;
    for (int index = 0; index < count; index++) {
        static const char *const sides[] = { "left", "right", "top", "bottom" };
        int side = choose(words[index], sides, 4, -1);
        Length length;
        if (side >= 0) { axis = side / 2; place[axis] = (Length){ 0, side % 2 * 100, 0 }; isSet[axis] = 1; continue; }
        if (strcmp(words[index], "center") == 0) {
            axis = isSet[0] || (index + 1 < count && isAmong(words[index + 1], "left right")) ? 1 : 0;
            place[axis] = (Length){ 0, 50, 0 };
            isSet[axis] = 1;
        } else if (readLength(words[index], fontSize, &length) && !length.isAuto) {
            if (count > 2 && axis >= 0) { // so far from that side
                int isFar = place[axis].percent == 100;
                place[axis].pixels += isFar ? -length.pixels : length.pixels;
                place[axis].percent += isFar ? -length.percent : length.percent;
            } else { axis = isSet[0]; place[axis] = length; isSet[axis] = 1; }
        }
    }
    for (int which = 0; which < 2; which++) if (count && !isSet[which]) place[which] = (Length){ 0, 50, 0 };
}

static void setBackdropSize(Backdrop *backdrop, char *const *words, int count, double fontSize) {
    backdrop->fit = FitOwnSize;
    backdrop->size[0] = backdrop->size[1] = (Length){ 0, 0, 1 };
    if (!count) return;
    if (isAmong(words[0], "cover contain")) { backdrop->fit = words[0][2] == 'v' ? FitCover : FitContain; return; }
    readLength(words[0], fontSize, &backdrop->size[0]);
    if (count > 1) readLength(words[1], fontSize, &backdrop->size[1]);
}

static int setRepeat(Backdrop *backdrop, const char *word) {
    static const char *const names[] = { "no-repeat", "repeat-x", "repeat-y", "repeat", "space", "round" };
    int kind = choose(word, names, 6, -1);
    if (kind >= 0) backdrop->repeat = kind > 3 ? 3 : (unsigned)kind;
    return kind >= 0;
}

static const Backdrop noBackdrop = { .size = { { 0, 0, 1 }, { 0, 0, 1 } }, .repeat = 3, .origin = BoxPadding }, noMask = { .size = { { 0, 0, 1 }, { 0, 0, 1 } }, .repeat = 3 };

// The first part of a value with several, separated by commas.
static const char *firstPart(const char *value) {
    const char *end = value + strlen(value), *comma = findOutside(value, end, ",");
    return comma < end ? copyToPool(sheet.pool, value, (size_t)(comma - value)) : value;
}

static int setBox(enum BoxKind *kind, const char *word) {
    static const char *const names[] = { "border-box", "padding-box", "content-box", "text", "no-clip", "border", "padding", "content", "fill-box", "stroke-box", "view-box" };
    int box = choose(word, names, 11, -1);
    if (box >= 0) *kind = box < 4 ? (enum BoxKind)box : box < 5 ? BoxBorder : box < 8 ? (enum BoxKind)(box - 5) : BoxBorder;
    return box >= 0;
}

static int setJoins(Backdrop *layer, const char *word) {
    int kind = CHOOSE(word, -1, "add", "subtract", "intersect", "exclude", "source-over", "source-out", "source-in", "xor");
    if (kind >= 0) layer->joins = kind & 3;
    return kind >= 0;
}

static int countParts(const char *value) {
    int count = 0;
    for (const char *from = value, *end = value + strlen(value); from < end; from = findOutside(from, end, ",") + 1) count++;
    return count;
}

// All that can be said about pictures behind an element or in front of its contents. color: or NULL.
static void setBackdrops(Backdrops *backdrops, uint32_t *color, uint32_t textColor, const char *value, double fontSize, const Backdrop *usual) {
    int layerCount = countParts(value), isMask = usual == &noMask;
    if (color) *color = 0;
    *backdrops = (Backdrops){ NULL, 0 };
    if (!layerCount || strcmp(value, "none") == 0) return;
    Backdrop *layers = backdrops->list = take((size_t)layerCount * sizeof *layers);
    for (const char *from = value, *end = value + strlen(value); from < end;) {
        const char *comma = findOutside(from, end, ","), *slash = findOutside(from, comma, "/");
        char *words[WORD_LIMIT], *place[WORD_LIMIT], *size[WORD_LIMIT];
        Backdrop *layer = &layers[backdrops->count++];
        *layer = *usual;
        layer->base = sheet.base;
        int count = splitWords(copyToPool(sheet.pool, from, (size_t)(slash - from)), words, 0), before = count, placeCount = 0, sizeCount = 0, boxes = 0, repeats = 0;
        if (slash < comma) {
            char *more[WORD_LIMIT];
            int moreCount = splitWords(copyToPool(sheet.pool, slash + 1, (size_t)(comma - slash - 1)), more, 0);
            for (int index = 0; index < moreCount && count < WORD_LIMIT; index++) words[count++] = more[index];
        }
        for (int index = 0; index < count; index++) {
            const char *address = addressIn(words[index]);
            enum BoxKind box;
            Length length;
            if (address) layer->picture = address;
            else if (strstr(words[index], "gradient(")) layer->gradient = readGradient(words[index], fontSize);
            else if (color && readColor(words[index], color)) continue;
            else if (color && isSameWord(words[index], "currentcolor")) *color = textColor;
            else if (setBox(&box, words[index])) { layer->clip = box; if (!boxes++ && box != BoxText) layer->origin = box; else if (box == BoxText && boxes == 1) boxes = 0; }
            else if (isMask && setJoins(layer, words[index])) continue;
            else if (isAmong(words[index], "repeat no-repeat space round") && repeats++) layer->repeat = (layer->repeat & 1) | (strcmp(words[index], "no-repeat") != 0 ? 2 : 0);
            else if (setRepeat(layer, words[index])) continue;
            else if (index >= before && sizeCount < 2 && (isAmong(words[index], "cover contain auto") || readLength(words[index], fontSize, &length))) size[sizeCount++] = words[index];
            else if (index < before && (isAmong(words[index], "left right top bottom center") || (readLength(words[index], fontSize, &length) && !length.isAuto))) place[placeCount++] = words[index];
        }
        setPlace(layer->place, place, placeCount, fontSize);
        setBackdropSize(layer, size, sizeCount, fontSize);
        from = comma + 1;
    }
}

// One property of theirs, whose values belong to one after another, and from the start again.
static void changeBackdrops(Backdrops *backdrops, enum Property property, const char *value, double fontSize, const Backdrop *usual) {
    int parts = countParts(value), old = backdrops->count, count = property == PropertyBackgroundImage || parts > old ? parts : old;
    if (!parts) return;
    Backdrop *layers = take((size_t)count * sizeof *layers);
    for (int index = 0; index < count; index++) {
        layers[index] = old ? backdrops->list[index % old] : *usual;
        if (index >= old) { layers[index].picture = NULL; layers[index].gradient = NULL; }
    }
    int index = 0;
    for (const char *from = value, *end = value + strlen(value); index < count; index++) {
        if (from >= end) from = value;
        const char *part = firstPart(from = skipBlanks(from, end));
        char *words[WORD_LIMIT];
        Backdrop *layer = &layers[index];
        Length both[2] = { { 0, 0, 0 }, { 0, 0, 0 } };
        int size = splitWords(part, words, 0);
        from = findOutside(from, end, ",") + 1;
        if (!size) continue;
        switch (property) {
        case PropertyBackgroundImage: layer->picture = addressIn(part); layer->gradient = layer->picture ? NULL : readGradient(part, fontSize); layer->base = sheet.base; break;
        case PropertyBackgroundPosition: setPlace(layer->place, words, size, fontSize); break;
        case PropertyBackgroundPositionX: case PropertyBackgroundPositionY: { int axis = property == PropertyBackgroundPositionY; setPlace(both, words, size, fontSize); layer->place[axis] = both[isAmong(words[0], "top bottom") ? 1 : 0]; break; }
        case PropertyBackgroundSize: setBackdropSize(layer, words, size, fontSize); break;
        case PropertyBackgroundRepeat: if (size == 2) layer->repeat = (strcmp(words[0], "no-repeat") != 0) | (strcmp(words[1], "no-repeat") != 0) << 1; else setRepeat(layer, words[0]); break;
        case PropertyBackgroundClip: setBox(&layer->clip, words[0]); break;
        case PropertyBackgroundOrigin: setBox(&layer->origin, words[0]); break;
        case PropertyMaskComposite: setJoins(layer, words[0]); break;
        default: break;
        }
    }
    *backdrops = (Backdrops){ layers, count };
}

// 0 4px 12px 2px color, inset ...
static const Shadow *readShadows(const char *value, double fontSize) {
    Shadow *first = NULL, **last = &first;
    if (strcmp(value, "none") == 0) return NULL;
    for (const char *from = value, *end = value + strlen(value); from < end; from = findOutside(from, end, ",") + 1) {
        char *words[WORD_LIMIT];
        double lengths[4] = { 0, 0, 0, 0 };
        int count = splitWords(firstPart(skipBlanks(from, end)), words, 0), lengthCount = 0;
        Shadow *shadow = take(sizeof *shadow);
        for (int index = 0; index < count; index++) {
            Amount amount;
            if (strcmp(words[index], "inset") == 0) shadow->isInside = 1;
            else if (readColor(words[index], &shadow->color)) shadow->hasColor = 1;
            else if (lengthCount < 4 && readAmount(words[index], fontSize, &amount)) lengths[lengthCount++] = amount.pixels;
        }
        if (lengthCount < 2) continue;
        shadow->x = lengths[0]; shadow->y = lengths[1]; shadow->softness = lengths[2] > 0 ? fmin(lengths[2], 400) : 0; shadow->spread = lengths[3];
        *last = shadow;
        last = &shadow->next;
    }
    return first;
}

static const Filter *readFilters(const char *value, double fontSize) {
    Filter *first = NULL, **last = &first;
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    for (int index = 0; index < count; index++) {
        char *open = strchr(words[index], '('), *inside = open ? open + 1 : NULL;
        if (!open || strncmp(words[index], "url(", 4) == 0) continue;
        *open = 0;
        size_t length = strlen(inside);
        if (length && inside[length - 1] == ')') inside[length - 1] = 0;
        int kind = CHOOSE(words[index], -1, "blur", "brightness", "contrast", "grayscale", "invert", "saturate", "sepia", "hue-rotate", "opacity", "drop-shadow");
        if (kind < 0) continue;
        Filter *filter = take(sizeof *filter);
        Amount amount;
        filter->kind = (enum FilterKind)kind;
        filter->amount = kind == FilterBlur || kind == FilterTurn ? 0 : 1;
        if (kind == FilterShadow) {
            const Shadow *shadow = readShadows(inside, fontSize);
            if (!shadow) continue;
            filter->x = shadow->x; filter->y = shadow->y; filter->amount = shadow->softness; filter->color = shadow->hasColor ? shadow->color : 0xFF000000;
        } else if (kind == FilterTurn) readAngle(inside, &filter->amount);
        else if (readAmount(inside, fontSize, &amount)) filter->amount = kind == FilterBlur ? fmin(fmax(0, amount.pixels), 200) : amount.percent != 0 ? amount.percent / 100 : amount.number;
        *last = filter;
        last = &filter->next;
    }
    return first;
}

static void readCorners(Length across[4], Length down[4], const char *value, double fontSize) {
    const char *end = value + strlen(value), *slash = findOutside(value, end, "/");
    for (int axis = 0; axis < 2; axis++) {
        const char *from = axis && slash < end ? slash + 1 : value, *to = axis && slash < end ? end : slash;
        char *words[WORD_LIMIT];
        Length lengths[4];
        int count = splitWords(copyToPool(sheet.pool, from, (size_t)(to - from)), words, 0);
        if (count < 1 || count > 4) return;
        for (int index = 0; index < count; index++) if (!readLength(words[index], fontSize, &lengths[index])) return;
        for (int corner = 0; corner < 4; corner++) (axis ? down : across)[corner] = lengths[corner < count ? corner : corner == 3 && count > 1 ? 1 : 0];
    }
}

// circle(), ellipse(), inset() and polygon(); NULL for others.
static const ClipShape *readClipShape(const char *value, double fontSize) {
    const char *open = strchr(value, '('), *close = open ? skipPiece(open, value + strlen(value)) : NULL;
    static const char *const names[] = { "polygon(", "inset(", "circle(", "ellipse(" };
    int kind = -1;
    for (int index = 0; index < 4; index++) if (strncmp(value, names[index], strlen(names[index])) == 0) kind = index;
    if (kind < 0) return NULL;
    char *words[WORD_LIMIT];
    const char *inside = copyToPool(sheet.pool, open + 1, (size_t)(close - open - 2));
    ClipShape *shape = take(sizeof *shape + (kind == 0 ? CLIP_POINT_LIMIT * sizeof shape->points[0] : 0));
    if (*close) setBox(&shape->box, copyToPool(sheet.pool, skipBlanks(close, close + strlen(close)), strlen(skipBlanks(close, close + strlen(close)))));
    shape->kind = kind == 0 ? ClipPolygon : kind == 1 ? ClipInset : ClipRound;
    if (kind == 0) {
        for (const char *from = inside, *end = inside + strlen(inside); from < end && shape->count < CLIP_POINT_LIMIT; from = findOutside(from, end, ",") + 1) {
            int count = splitWords(firstPart(skipBlanks(from, end)), words, 0);
            if (count == 1 && isAmong(words[0], "evenodd nonzero")) { shape->isEvenOdd = *words[0] == 'e'; continue; }
            if (count == 2 && readLength(words[0], fontSize, &shape->points[shape->count][0]) && readLength(words[1], fontSize, &shape->points[shape->count][1])) shape->count++;
        }
        return shape;
    }
    int count = splitWords(inside, words, 0), about = 0;
    while (about < count && !isAmong(words[about], "at round")) about++;
    if (kind == 1) {
        const char *round = strstr(inside, "round");
        setSides(shape->inset, round ? copyToPool(sheet.pool, inside, (size_t)(round - inside)) : inside, fontSize);
        Length down[4];
        if (round) readCorners(shape->radius, down, round + 5, fontSize);
        return shape;
    }
    shape->isCircle = kind == 2;
    shape->center[0] = shape->center[1] = (Length){ 0, 50, 0 };
    shape->reachKind[0] = shape->reachKind[1] = 1;
    for (int index = 0; index < about && index < 2; index++) {
        if (isAmong(words[index], "closest-side farthest-side")) shape->reachKind[index] = *words[index] == 'c' ? 1 : 2;
        else if (readLength(words[index], fontSize, &shape->reach[index])) shape->reachKind[index] = 0;
    }
    if (about < count) setPlace(shape->center, words + about + 1, count - about - 1, fontSize);
    return shape;
}

static double readRatio(const char *value) { // 16 / 9, 1.5, or auto and one of these
    while (*value && !isdigit((unsigned char)*value) && *value != '.') value++;
    char *end;
    double across = strtod(value, &end), down = 1;
    while (isBlank(*end)) end++;
    if (*end == '/') down = strtod(end + 1, NULL);
    return across > 0 && down > 0 ? across / down : 0;
}

static enum Inside insideFor(const char *value) {
    return strstr(value, "flex") || strstr(value, "-box") ? InsideFlex : strstr(value, "grid") ? InsideGrid : isAmong(value, "table inline-table") ? InsideTable : InsideFlow;
}

static enum Display displayFor(const char *value, enum Display usual) {
    if (isAmong(value, "none")) return DisplayNone;
    if (isAmong(value, "inline")) return DisplayInline;
    if (isAmong(value, "contents")) return DisplayContents;
    if (isAmong(value, "list-item")) return DisplayListItem;
    if (isAmong(value, "inline-block inline-flex inline-grid inline-table -webkit-inline-box")) return DisplayInlineBlock;
    if (isAmong(value, "block flex grid flow-root table -webkit-box -webkit-flex")) return DisplayBlock;
    if (isAmong(value, "table-row-group table-header-group table-footer-group")) return DisplayRowGroup;
    if (isAmong(value, "table-row")) return DisplayRow;
    if (isAmong(value, "table-cell")) return DisplayCell;
    if (isAmong(value, "table-caption")) return DisplayCaption;
    if (isAmong(value, "table-column table-column-group")) return DisplayColumn;
    return usual;
}

static enum Place placeFor(const char *value) {
    const char *last = strrchr(value, ' ');
    if (last) value = last + 1;             // "safe center"
    if (isAmong(value, "start flex-start self-start left baseline")) return PlaceStart;
    if (isAmong(value, "center")) return PlaceCenter;
    if (isAmong(value, "end flex-end self-end right")) return PlaceEnd;
    if (isAmong(value, "stretch")) return PlaceStretch;
    if (isAmong(value, "space-between")) return PlaceBetween;
    if (isAmong(value, "space-around")) return PlaceAround;
    return isAmong(value, "space-evenly") ? PlaceEvenly : PlaceNormal;
}

static void setTwoPlaces(enum Place *down, enum Place *across, const char *value) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    if (count) { *down = placeFor(words[0]); *across = placeFor(words[count - 1]); }
}

static void setFlex(Style *style, const char *value) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0), numbers = 0;
    if (count == 1 && isAmong(value, "none auto")) { style->grow = style->shrink = *value == 'a'; style->basis = (Length){ 0, 0, 1 }; return; }
    style->grow = style->shrink = 1;
    style->basis = (Length){ 0, 0, 0 };
    for (int index = 0; index < count; index++) {
        Amount amount;
        int isNumber = readAmount(words[index], style->font.size, &amount) && amount.pixels == 0 && amount.percent == 0 && !strpbrk(words[index], "%p");
        if (isNumber && numbers < 2) { if (numbers++) style->shrink = amount.number; else style->grow = amount.number; }
        else readLength(words[index], style->font.size, &style->basis);
    }
}

static void setFlow(Style *style, const char *value) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    for (int index = 0; index < count; index++) {
        if (strstr(words[index], "wrap")) style->wraps = strcmp(words[index], "nowrap") != 0;
        else { style->isColumn = strncmp(words[index], "column", 6) == 0; style->isReversed = strstr(words[index], "reverse") != NULL; }
    }
}

// The columns or rows of a grid.
static void readTracks(Tracks *tracks, const char *value, double fontSize, int depth) {
    for (const char *end = value + strlen(value), *from = value; from < end;) {
        while (from < end && isBlank(*from)) from++;
        const char *start = from;
        while (from < end && !isBlank(*from)) from = skipPiece(from, end);
        if (from == start || *start == '[') continue;
        char *word = copyToPool(sheet.pool, start, (size_t)(from - start)), *inside = strchr(word, '(');
        Track track = { { 0, 0, 1 }, { 0, 0, 1 }, 0, RepeatOnce };
        if (inside && (strncmp(word, "repeat(", 7) == 0 || strncmp(word, "minmax(", 7) == 0)) {
            char *last = word + strlen(word) - 1, *comma = (char *)findOutside(++inside, last, ",");
            if (comma == last) continue;
            *last = *comma++ = 0;
            while (isBlank(*inside)) inside++;
            while (isBlank(*comma)) comma++;
            for (char *blank = comma + strlen(comma); blank > comma && isBlank(blank[-1]);) *--blank = 0;
            for (char *blank = inside + strlen(inside); blank > inside && isBlank(blank[-1]);) *--blank = 0;
            if (word[0] == 'r') {
                int isFit = strcmp(inside, "auto-fit") == 0, isFill = strcmp(inside, "auto-fill") == 0, before = tracks->count;
                for (int times = isFit || isFill ? 1 : atoi(inside); times > 0 && depth < 2 && tracks->count < 200; times--) readTracks(tracks, comma, fontSize, depth + 1);
                if (isFit || isFill) for (int index = before; index < tracks->count; index++) tracks->tracks[index].repeat = isFit ? RepeatFit : RepeatFill;
                continue;
            }
            readLength(inside, fontSize, &track.least);
            if (strlen(comma) > 2 && strcmp(comma + strlen(comma) - 2, "fr") == 0) track.fraction = strtod(comma, NULL); else readLength(comma, fontSize, &track.most);
        } else if (strlen(word) > 2 && strcmp(word + strlen(word) - 2, "fr") == 0) track.fraction = strtod(word, NULL);
        else if (readLength(word, fontSize, &track.least)) track.most = track.least;
        else if (!isAmong(word, "auto") && !inside) continue;
        if (tracks->count % 16 == 0) {
            Track *longer = take((size_t)(tracks->count + 16) * sizeof *longer);
            if (tracks->count) memcpy(longer, tracks->tracks, (size_t)tracks->count * sizeof *longer);
            tracks->tracks = longer;
        }
        tracks->tracks[tracks->count++] = track;
    }
}

static void setTracks(Tracks *tracks, const char *value, double fontSize) { *tracks = (Tracks){ NULL, 0 }; if (!isAmong(value, "none")) readTracks(tracks, value, fontSize, 0); }

static void setLine(Lines *lines, const char *word, int isEnd) {
    while (isBlank(*word)) word++;
    if (strncmp(word, "span", 4) == 0) lines->span = atoi(word + 4); else if (isEnd) lines->end = atoi(word); else lines->start = atoi(word);
}

static void setLines(Lines *lines, const char *value) { // 1 / 3, or 2 / span 2
    const char *slash = strchr(value, '/');
    *lines = (Lines){ 0, 0, 0 };
    setLine(lines, value, 0);
    if (slash) setLine(lines, slash + 1, 1);
}

static void setTemplate(Style *style, const char *value) { // rows / columns, or the names of the parts / columns
    const char *end = value + strlen(value), *slash = findOutside(value, end, "/");
    char *rows = copyToPool(sheet.pool, value, (size_t)(slash - value));
    style->areas = strpbrk(rows, "\"'") ? rows : NULL;
    setTracks(&style->rows, style->areas ? "none" : rows, style->font.size);
    setTracks(&style->columns, slash < end ? slash + 1 : "none", style->font.size);
}

static void setArea(Style *style, const char *value) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 1);
    if (count == 1 && !isdigit((unsigned char)*words[0]) && *words[0] != '-') { style->area = words[0]; return; }
    Lines *lines[] = { &style->rowLines, &style->columnLines };
    for (int index = 0; index < count && index < 4 && !strstr(value, "span"); index++) setLine(lines[index % 2], words[index], index > 1);
}

#define STEP_LIMIT 32
static const TurnSteps *readMoves(const char *value, double fontSize) {
    TurnStep list[STEP_LIMIT];
    int count = 0;
    const char *end = value + strlen(value);
    while (count < STEP_LIMIT && (value = skipBlanks(value, end)) < end) {
        const char *open = strchr(value, '(');
        if (!open || !isalpha((unsigned char)*value)) break;
        const char *close = skipPiece(open, end);
        char *name = smallCopy(value, open);
        TurnStep step = { .kind = StepMatrix };
        double *n = step.numbers;
        Length lengths[4] = { { 0, 0, 0 } };
        int parts = 0, kind;
        for (const char *from = open + 1; from < close - 1 && parts < 16; parts++) {
            const char *comma = findOutside(from, close - 1, ",");
            char *part = copyToPool(sheet.pool, skipBlanks(from, comma), (size_t)(comma - skipBlanks(from, comma)));
            for (size_t last = strlen(part); last && isBlank(part[last - 1]);) part[--last] = 0;
            Amount amount;
            if (isAngle(part)) readWholeAngle(part, &n[parts]);
            else if (readAmount(part, fontSize, &amount)) { n[parts] = amount.percent != 0 ? amount.percent / 100 : amount.number != 0 ? amount.number : amount.pixels; if (parts < 4) lengths[parts] = (Length){ amount.pixels, amount.percent, 0 }; }
            from = comma + 1;
        }
        value = close;
        if (!parts) continue;
        kind = CHOOSE(name, -1, "translate", "translate3d", "translatex", "translatey", "translatez", "scale", "scale3d", "scalex", "scaley", "scalez", "rotate", "rotatez", "rotatex", "rotatey", "rotate3d", "skew", "skewx", "skewy", "matrix", "matrix3d", "perspective");
        if (kind < 0) continue;
        double first = n[0], second = n[1], third = n[2];
        if (kind < 5) {
            step.kind = StepMove;
            step.move[0] = kind == 0 || kind == 1 || kind == 2 ? lengths[0] : (Length){ 0, 0, 0 };
            step.move[1] = kind == 3 ? lengths[0] : kind < 2 ? lengths[1] : (Length){ 0, 0, 0 };
            memset(n, 0, sizeof step.numbers);
            n[0] = kind == 1 ? lengths[2].pixels : kind == 4 ? lengths[0].pixels : 0;
        } else if (kind < 10) {
            step.kind = StepScale;
            n[0] = kind < 8 ? first : 1; n[1] = kind == 5 ? (parts > 1 ? second : first) : kind == 6 ? second : kind == 8 ? first : 1; n[2] = kind == 6 ? third : kind == 9 ? first : 1;
        } else if (kind < 15) {
            step.kind = StepRotate;
            if (kind < 14) { n[0] = kind == 12; n[1] = kind == 13; n[2] = kind < 12; n[3] = first; }
        } else if (kind < 18) { step.kind = StepSkew; n[0] = kind == 17 ? 0 : first; n[1] = kind == 15 ? second : kind == 17 ? first : 0; }
        else if (kind == 18) {
            double m[6];
            memcpy(m, n, sizeof m);
            for (int place = 0; place < 16; place++) n[place] = place % 5 == 0;
            n[0] = m[0]; n[1] = m[1]; n[4] = m[2]; n[5] = m[3]; n[12] = m[4]; n[13] = m[5];
        } else if (kind == 20) { step.kind = StepPerspective; n[0] = lengths[0].pixels; }
        list[count++] = step;
    }
    if (!count) return NULL;
    TurnSteps *steps = take(sizeof *steps + (size_t)count * sizeof list[0]);
    steps->count = count;
    memcpy(steps->steps, list, (size_t)count * sizeof list[0]);
    return steps;
}

// translate, rotate and scale as properties: as if they were in transform.
static const TurnSteps *readOwnMove(enum Property property, const char *value, double fontSize) {
    char *words[WORD_LIMIT], text[200];
    int count = splitWords(value, words, 0), axis = -1;
    if (!count || strcmp(words[0], "none") == 0) return NULL;
    if (property == PropertyTranslate) snprintf(text, sizeof text, "translate3d(%.50s,%.50s,%.50s)", words[0], count > 1 ? words[1] : "0", count > 2 ? words[2] : "0");
    else if (property == PropertyScale) snprintf(text, sizeof text, "scale(%.50s,%.50s)", words[0], count > 1 ? words[1] : words[0]);
    else {
        if (count == 2) axis = CHOOSE(words[0], -1, "x", "y", "z");
        if (count == 4) snprintf(text, sizeof text, "rotate3d(%.40s,%.40s,%.40s,%.40s)", words[0], words[1], words[2], words[3]);
        else snprintf(text, sizeof text, "rotate%s(%.60s)", axis == 0 ? "X" : axis == 1 ? "Y" : "", words[count - 1]);
    }
    return readMoves(text, fontSize);
}

// Which group a property is in that can be on its way; 0: none, it is at once as it is to be.
static unsigned groupOf(enum Property property) {
    switch (property) {
    case PropertyOpacity: return GroupOpacity;
    case PropertyTransform: case PropertyTranslate: case PropertyRotate: case PropertyScale: case PropertyTransformOrigin: return GroupTurn;
    case PropertyColor: case PropertyTextFillColor: case PropertyTextDecorationColor: return GroupColor;
    case PropertyBackground: return GroupBackground | GroupPictures;
    case PropertyBackgroundColor: return GroupBackground;
    case PropertyBackgroundImage: case PropertyBackgroundPosition: case PropertyBackgroundPositionX: case PropertyBackgroundPositionY: case PropertyBackgroundSize: return GroupPictures;
    case PropertyBorder: case PropertyBorderTop: case PropertyBorderRight: case PropertyBorderBottom: case PropertyBorderLeft: case PropertyBorderColor: case PropertyBorderTopColor: case PropertyBorderRightColor: case PropertyBorderBottomColor: case PropertyBorderLeftColor: return GroupEdges;
    case PropertyBoxShadow: return GroupShadows;
    case PropertyTextShadow: return GroupTextShadows;
    case PropertyFilter: case PropertyBackdropFilter: return GroupFilters;
    case PropertyOutline: case PropertyOutlineColor: case PropertyOutlineOffset: return GroupOutline;
    case PropertyBorderRadius: case PropertyBorderTopLeftRadius: case PropertyBorderTopRightRadius: case PropertyBorderBottomRightRadius: case PropertyBorderBottomLeftRadius: return GroupCorners;
    case PropertyVisibility: return GroupSight;
    default: return 0;
    }
}

static int readTime(const char *word, double *time) {
    char *end;
    double value = strtod(word, &end);
    if (end == word || (strcmp(end, "s") != 0 && strcmp(end, "ms") != 0)) return 0;
    *time = *end == 's' ? value * 1000 : value;
    return 1;
}

static int readEase(const char *word, Ease *ease) {
    static const Ease named[] = { { 0.25, 0.1, 0.25, 1, 0, 0 }, { 0, 0, 1, 1, 0, 0 }, { 0.42, 0, 1, 1, 0, 0 }, { 0, 0, 0.58, 1, 0, 0 }, { 0.42, 0, 0.58, 1, 0, 0 }, { 0, 0, 1, 1, 1, 1 }, { 0, 0, 1, 1, 1, 0 } };
    int which = CHOOSE(word, -1, "ease", "linear", "ease-in", "ease-out", "ease-in-out", "step-start", "step-end");
    if (which >= 0) { *ease = named[which]; return 1; }
    const char *open = strchr(word, '(');
    if (!open) return 0;
    double numbers[4] = { 0, 0, 1, 1 };
    int count = 0;
    for (const char *at = open + 1; count < 4 && *at;) { char *end; numbers[count] = strtod(at, &end); if (end == at) break; count++; at = end; while (*at == ',' || isBlank(*at)) at++; }
    if (strncmp(word, "cubic-bezier", 12) == 0 && count == 4) { *ease = (Ease){ fmax(0, fmin(1, numbers[0])), numbers[1], fmax(0, fmin(1, numbers[2])), numbers[3], 0, 0 }; return 1; }
    if (strncmp(word, "steps", 5) == 0 && count) { *ease = (Ease){ 0, 0, 1, 1, numbers[0] < 1 ? 1 : numbers[0] > 1000 ? 1000 : (int)numbers[0], strstr(word, "start") != NULL }; return 1; }
    *ease = named[1];       // linear(...) and others
    return 1;
}

static const Motion usualMotion = { NULL, GroupEnd - 1, 0, 0, 1, { 0.25, 0.1, 0.25, 1, 0, 0 }, 0, 0, 0 };

static unsigned groupsNamed(const char *word) {
    if (strcmp(word, "all") == 0) return GroupEnd - 1;
    const char *known = word[0] == '-' ? NULL : word;
    for (size_t index = 0; !known && index < sizeof aliases / sizeof aliases[0]; index++) if (strcmp(aliases[index].name, word) == 0) known = aliases[index].usual;
    for (int property = 0; known && property < PropertyCount; property++) if (strcmp(properties[property].name, known) == 0) return groupOf((enum Property)property);
    return 0;
}

static int setMotionWord(Motion *motion, const char *word, int isAnimation, int *times) {
    double time;
    static const char *const directions[] = { "normal", "reverse", "alternate", "alternate-reverse" }, *const fills[] = { "none", "forwards", "backwards", "both" };
    int which;
    if (readTime(word, &time)) { if ((*times)++) motion->delay = time; else motion->duration = fmax(0, time); return 1; }
    if (readEase(word, &motion->ease)) return 1;
    if (!isAnimation) { if (strcmp(word, "allow-discrete") != 0 && strcmp(word, "normal") != 0) motion->groups = groupsNamed(word); return 1; }
    if (strcmp(word, "infinite") == 0) { motion->times = 1e9; return 1; }
    if ((which = choose(word, directions, 4, -1)) >= 0) { motion->direction = which; return 1; }
    if (which < 0 && (which = choose(word, fills, 4, -1)) > 0) { motion->fill = which; return 1; }
    if (isAmong(word, "running paused")) { motion->isPaused = *word == 'p'; return 1; }
    if (isdigit((unsigned char)*word) || *word == '.') { motion->times = strtod(word, NULL); return 1; }
    if (strcmp(word, "none") != 0) { motion->name = *word == '"' || *word == '\'' ? copyToPool(sheet.pool, word + 1, strlen(word) > 1 ? strlen(word) - 2 : 0) : copyToPool(sheet.pool, word, strlen(word)); sheet.document->hasAnimations = 1; }
    return 1;
}

static void setMotions(Motions *motions, enum Property property, const char *value) {
    int isAnimation = property >= PropertyAnimation, isWhole = property == PropertyAnimation || property == PropertyTransition, parts = countParts(value), old = isWhole ? 0 : motions->count, count = parts > old ? parts : old;
    if (isWhole && strcmp(value, "none") == 0) { *motions = (Motions){ NULL, 0 }; return; }
    if (!parts || count > 32) return;
    Motion *list = take((size_t)count * sizeof *list);
    const char *from = value, *end = value + strlen(value);
    for (int index = 0; index < count; index++) {
        list[index] = old ? motions->list[index % old] : usualMotion;
        if (from >= end) from = value;
        char *words[WORD_LIMIT];
        int size = splitWords(firstPart(skipBlanks(from, end)), words, 0), times = 0;
        from = findOutside(from, end, ",") + 1;
        double time;
        if (isWhole) for (int word = 0; word < size; word++) setMotionWord(&list[index], words[word], isAnimation, &times);
        else if (!size) continue;
        else if (property == PropertyTransitionProperty) list[index].groups = groupsNamed(words[0]);
        else if (property == PropertyAnimationName) { list[index].name = NULL; setMotionWord(&list[index], words[0], 1, &times); }
        else if (property == PropertyTransitionDuration || property == PropertyAnimationDuration) { if (readTime(words[0], &time)) list[index].duration = fmax(0, time); }
        else if (property == PropertyTransitionDelay || property == PropertyAnimationDelay) { if (readTime(words[0], &time)) list[index].delay = time; }
        else setMotionWord(&list[index], words[0], isAnimation, &times);
        if (property == PropertyAnimationFill && strcmp(words[0], "none") == 0) list[index].fill = 0;
    }
    *motions = (Motions){ list, count };
}

static void keepMotions(Style *style, const Style *old) {
    Motions *now[2] = { &style->transitions, &style->animations };
    const Motions *before[2] = { &old->transitions, &old->animations };
    for (int kind = 0; kind < 2; kind++) {
        int index = 0;
        if (now[kind]->count != before[kind]->count) continue;
        for (; index < now[kind]->count; index++) {
            Motion alike;
            const Motion *other = &before[kind]->list[index];
            memcpy(&alike, &now[kind]->list[index], sizeof alike);
            if (alike.name != other->name && (!alike.name || !other->name || strcmp(alike.name, other->name) != 0)) break;
            alike.name = other->name;
            if (memcmp(&alike, other, sizeof alike) != 0) break;
        }
        if (index == now[kind]->count) now[kind]->list = before[kind]->list;
    }
}

// All that turns an element, in the order it counts.
static void joinMoves(Style *style) {
    style->moves = joinedSteps(style->ownMoves, sheet.pool);
    if ((style->ownMoves[0] || style->ownMoves[1] || style->ownMoves[2]) && !style->turn) style->turn = "";
    if (style->moves && style->display == DisplayInline && !(sheet.subject && !sheet.isGenerated && isAmong(sheet.subject->name, "img svg input button select textarea"))) { // lines are not turned
        style->moves = NULL;
        memset(style->ownMoves, 0, sizeof style->ownMoves);
    }
    settleMoves(style);
}

static void setTwoLengths(Length *first, Length *second, const char *value, double fontSize) {
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    if (count) { readLength(words[0], fontSize, first); readLength(words[count - 1], fontSize, second); }
}

static enum ListStyle listStyleFor(const char *value, enum ListStyle usual) {
    static const char *const names[] = { "disc", "circle", "square", "decimal", "lower-alpha", "upper-alpha", "lower-roman", "upper-roman", "none" };
    char *words[WORD_LIMIT];
    int count = splitWords(value, words, 0);
    for (int index = 0; index < count; index++) {
        if (isAmong(words[index], "lower-latin upper-latin")) return *words[index] == 'l' ? ListLowerLetters : ListUpperLetters;
        int name = choose(words[index], names, 9, -1);
        if (name >= 0) return (enum ListStyle)name;
    }
    return usual;
}

static void takeInherited(Style *style, const Style *from, enum Property property) {
    memcpy((char *)style + properties[property].offset, (const char *)from + properties[property].offset, properties[property].size);
}

static const Style plainStyle = {
    .color = 0xFF000000, .font = { 16, 400, 0, 0, 0 }, .textAlign = AlignStart, .lineHeight = { 0, 0, 1 }, .width = { 0, 0, 1 }, .height = { 0, 0, 1 }, .leastWidth = { 0, 0, 1 }, .mostWidth = { 0, 0, 1 },
    .leastHeight = { 0, 0, 1 }, .mostHeight = { 0, 0, 1 }, .offsets = { { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 } },
    .borders = { { 3, 0, 0, 0, LineSolid }, { 3, 0, 0, 0, LineSolid }, { 3, 0, 0, 0, LineSolid }, { 3, 0, 0, 0, LineSolid } }, .outline = { 3, 0, 0, 0, LineSolid }, .opacity = 1,
    .origin = { { 0, 50, 0 }, { 0, 50, 0 } }, .eye = { { 0, 50, 0 }, { 0, 50, 0 } }, .objectPlace = { { 0, 50, 0 }, { 0, 50, 0 } }, .shrink = 1, .basis = { 0, 0, 1 },
    .stopColor = 0xFF000000, .stopOpacity = 1, .zoom = 1
};

// MARK: Paint of drawings

static const Ink plainInk = { .fill = { PaintColor, 0xFF000000, NULL }, .fillOpacity = 1, .strokeOpacity = 1, .width = 1, .miter = 4 };

// What is after the # in url(#name) or url(file#name).
static const char *nameInAddress(const char *value) {
    const char *address = addressIn(firstPart(value)), *mark = address ? strchr(address, '#') : NULL;
    return mark && mark[1] ? mark + 1 : NULL;
}

static void setPaint(Paint *paint, const char *value) {
    uint32_t color;
    if (strncmp(value, "url(", 4) == 0) {
        const char *after = skipPiece(value + 3, value + strlen(value)), *name = nameInAddress(copyToPool(sheet.pool, value, (size_t)(after - value)));
        while (isBlank(*after)) after++;
        *paint = (Paint){ name ? PaintServer : PaintNone, 0, name };
        if (readColor(after, &color)) paint->color = color;
    } else if (strcmp(value, "none") == 0) *paint = (Paint){ PaintNone, 0, NULL };
    else if (isSameWord(value, "currentcolor") || isAmong(value, "context-fill context-stroke")) *paint = (Paint){ PaintText, 0, NULL };
    else if (readColor(value, &color)) *paint = (Paint){ PaintColor, color, NULL };
}

static double readShare(const char *value, double usual) { // a number or percent
    char *end;
    double part = strtod(value, &end);
    if (end == value || !(part > -1e9 && part < 1e9)) return usual;
    return *end == '%' ? part / 100 : part;
}

static void setInk(Style *style, const Style *around, enum Property property, const char *value) {
    Ink *ink = take(sizeof *ink);
    const Ink *other = NULL;
    double size = style->font.size;
    Length length;
    *ink = style->ink ? *style->ink : plainInk;
    if (isAmong(value, "inherit unset")) other = around->ink ? around->ink : &plainInk;
    if (isAmong(value, "initial")) other = &plainInk;
    if (*value == 'r' && isAmong(value, "revert revert-layer")) return;
    switch (property) {
    case PropertyFill: if (other) ink->fill = other->fill; else setPaint(&ink->fill, value); break;
    case PropertyStroke: if (other) ink->stroke = other->stroke; else setPaint(&ink->stroke, value); break;
    case PropertyFillOpacity: ink->fillOpacity = other ? other->fillOpacity : readShare(value, ink->fillOpacity); break;
    case PropertyStrokeOpacity: ink->strokeOpacity = other ? other->strokeOpacity : readShare(value, ink->strokeOpacity); break;
    case PropertyFillRule: ink->isEvenOdd = other ? other->isEvenOdd : strcmp(value, "evenodd") == 0; break;
    case PropertyClipRule: ink->clipsEvenOdd = other ? other->clipsEvenOdd : strcmp(value, "evenodd") == 0; break;
    case PropertyStrokeWidth: if (other) ink->width = other->width; else if (strspn(value, "0123456789.") == strlen(value)) ink->width = strtod(value, NULL); else if (readLength(value, size, &length) && !length.isAuto) ink->width = pixelsOf(length, 24); break;
    case PropertyStrokeLinecap: ink->end = other ? other->end : (enum LineEnd)CHOOSE(value, EndFlat, "butt", "round", "square"); break;
    case PropertyStrokeLinejoin: ink->join = other ? other->join : (enum LineJoin)CHOOSE(value, JoinMiter, "miter", "round", "bevel"); break;
    case PropertyStrokeMiterlimit: ink->miter = other ? other->miter : readShare(value, 4); break;
    case PropertyStrokeDashoffset: ink->dashOffset = other ? other->dashOffset : readShare(value, 0); break;
    case PropertyTextAnchor: ink->anchor = other ? other->anchor : (enum TextAlign)CHOOSE(value, AlignLeft, "start", "middle", "end"); break;
    case PropertyStrokeDasharray: {
        double dashes[32], all = 0;
        int count = 0;
        if (other) { ink->dashes = other->dashes; ink->dashCount = other->dashCount; break; }
        ink->dashes = NULL;
        ink->dashCount = 0;
        for (const char *from = value; count < 16;) {
            char *end;
            while (isBlank(*from) || *from == ',') from++;
            if (!isdigit((unsigned char)*from) && *from != '.') break;
            double dash = strtod(from, &end);
            if (dash > 1e9) return;
            dashes[count++] = dash;
            all += dash;
            from = end + strspn(end, "abcdefghijklmnopqrstuvwxyz%");
        }
        if (all <= 0) break;
        if (count % 2) { memcpy(dashes + count, dashes, (size_t)count * sizeof *dashes); count *= 2; }
        ink->dashes = memcpy(take((size_t)count * sizeof *dashes), dashes, (size_t)count * sizeof *dashes);
        ink->dashCount = count;
        break;
    }
    default: break;
    }
    style->ink = ink;
}

static void apply(Style *style, const Style *around, enum Property property, const char *value, int isWord);

// `isWord`: the value is one of those that every property knows.
static void apply(Style *style, const Style *around, enum Property property, const char *value, int isWord) {
    double size = style->font.size;
    Amount amount;
    uint32_t color;
    if (property >= PropertyFill && property <= PropertyTextAnchor) { double zoom = zoomNow; zoomNow = 1; setInk(style, around, property, value); zoomNow = zoom; return; }     // a drawing is zoomed as a whole
    if (isWord) {
        if (*value == 'r') return;
        if (*value == 'i' && value[2] == 'h' && !properties[property].isInherited) style->takesOwn = 1;
        int isAround = strcmp(value, "inherit") == 0 || (*value == 'u' && properties[property].isInherited);
        takeInherited(style, isAround ? around : &plainStyle, property);
        if (!isAround && (property == PropertyFont || property == PropertyFontSize)) style->font.size *= zoomNow;
        return;
    }
    switch (property) {
    case PropertyColor: if (readColor(value, &color)) style->color = color; else if (isSameWord(value, "currentcolor")) style->color = around->color; break;
    case PropertyFont: setFont(style, value, &around->font); break;
    case PropertyFontSize: setFontSize(&style->font, value, &around->font); break;
    case PropertyFontWeight: style->font.weight = weightFor(value, around->font.weight); break;
    case PropertyTextWrap: case PropertyTextWrapStyle: style->isBalanced = strstr(value, "balance") != NULL; if (strstr(value, "nowrap")) style->whiteSpace = SpaceNoWrap; else if (strcmp(value, "wrap") == 0 && style->whiteSpace == SpaceNoWrap) style->whiteSpace = SpaceNormal; break;
    case PropertyTextFillColor: style->hasFillColor = readColor(value, &style->fillColor); break;
    case PropertyTableLayout: style->hasFixedTable = strcmp(value, "fixed") == 0; break;
    case PropertyContainerType: style->isContainer = isAmong(value, "inline-size size"); sheet.document->hasContainers |= style->isContainer; break;
    case PropertyContainerName: style->containerName = strcmp(value, "none") == 0 ? NULL : copyToPool(sheet.pool, value, strlen(value)); break;
    case PropertyContainerProperty: {
        const char *slash = strchr(value, '/');
        size_t length = slash ? (size_t)(slash - value) : strlen(value);
        while (length && isBlank(value[length - 1])) length--;
        style->containerName = copyToPool(sheet.pool, value, length);
        style->isContainer = slash && strstr(slash, "size") != NULL;
        sheet.document->hasContainers |= style->isContainer;
        break;
    }
    case PropertyNumericFont: if (strstr(value, "tabular-nums")) style->font.scale |= FONT_TABULAR; else style->font.scale &= ~(unsigned)FONT_TABULAR; break;
    case PropertyOverflowWrap: case PropertyWordWrap: if (style->breaksWords < 3) style->breaksWords = strcmp(value, "anywhere") == 0 ? 2 : strcmp(value, "break-word") == 0; break;
    case PropertyWordBreak: style->breaksWords = strcmp(value, "break-all") == 0 ? 3 : strcmp(value, "break-word") == 0 ? 2 : style->breaksWords == 3 ? 0 : style->breaksWords; break;
    case PropertyDirection: style->isRightToLeft = strcmp(value, "rtl") == 0; break;
    case PropertyFontStyle: style->font.isItalic = strncmp(value, "normal", 6) != 0; break;
    case PropertyFontFamily: setFamily(&style->font, value); break;
    case PropertyLineHeight: setLineHeight(&style->lineHeight, value, size); break;
    case PropertyLetterSpacing: { Length length; if (readLength(value, size, &length)) style->letterSpacing = length.pixels; break; }
    case PropertyTextIndent: readLength(value, size, &style->textIndent); break;
    case PropertyTextAlign: style->alignsBlocks = strncmp(value, "-webkit-", 8) == 0; style->textAlign = strstr(value, "center") ? AlignCenter : isAmong(value, "right -webkit-right") || (strcmp(value, "end") == 0 && !style->isRightToLeft) ? AlignRight : isAmong(value, "start justify") ? AlignStart : AlignLeft; break;
    case PropertyWhiteSpaceProperty: style->whiteSpace = (enum WhiteSpace)CHOOSE(value, SpaceNormal, "normal", "nowrap", "pre", "pre-wrap", "pre-line", "break-spaces"); if ((int)style->whiteSpace == 5) style->whiteSpace = SpacePreWrap; break;
    case PropertyTextTransform: style->textCase = (enum TextCase)CHOOSE(value, CaseAsIs, "none", "uppercase", "lowercase", "capitalize"); break;
    case PropertyListStyleProperty: case PropertyListStyleType: style->listStyle = listStyleFor(value, style->listStyle); break;
    case PropertyVisibility: style->isHidden = strcmp(value, "visible") != 0; break;
    case PropertyTextDecoration: setDecoration(style, value, 1); break;
    case PropertyTextDecorationLine: { Ruling ruling = style->ruling; setDecoration(style, value, 1); style->ruling = ruling; break; }
    case PropertyTextDecorationColor: case PropertyTextDecorationStyle: if (isSameWord(value, "currentcolor")) style->ruling.hasColor = 0; else { int had = style->hasOwnLines; setDecoration(style, value, 0); style->hasOwnLines = had; } break;
    case PropertyTextDecorationThickness: { Length length; style->ruling.hasThickness = readLength(value, size, &length) && !length.isAuto; if (style->ruling.hasThickness) style->ruling.thickness = pixelsOf(length, size); break; }
    case PropertyTextUnderlineOffset: { Length length; style->ruling.hasOffset = readLength(value, size, &length) && !length.isAuto; if (style->ruling.hasOffset) style->ruling.offset = pixelsOf(length, size); break; }
    case PropertyWordSpacing: { Length length; if (readLength(value, size, &length)) style->wordSpacing = pixelsOf(length, 0); break; }
    case PropertyDisplayProperty: style->display = displayFor(value, style->display); style->inside = insideFor(value); break;
    case PropertyPositionProperty: style->position = (enum Position)CHOOSE(value, PositionStatic, "static", "relative", "absolute", "fixed", "sticky", "-webkit-sticky"); if ((int)style->position == 5) style->position = PositionSticky; break;
    case PropertyVerticalAlignProperty: style->verticalAlign = (enum VerticalAlign)CHOOSE(value, VerticalBaseline, "baseline", "sub", "super", "top", "middle", "bottom"); break;
    case PropertyBackground: setBackdrops(&style->backdrop, &style->background, style->color, value, size, &noBackdrop); break;
    case PropertyBackgroundColor: if (readColor(value, &color)) style->background = color; else if (isSameWord(value, "currentcolor")) style->background = style->color; break;
    case PropertyBackgroundImage: case PropertyBackgroundPosition: case PropertyBackgroundPositionX: case PropertyBackgroundPositionY: case PropertyBackgroundSize: case PropertyBackgroundRepeat: case PropertyBackgroundClip: case PropertyBackgroundOrigin:
        changeBackdrops(&style->backdrop, property, value, size, &noBackdrop); break;
    case PropertyObjectPosition: { char *words[WORD_LIMIT]; int count = splitWords(value, words, 0); setPlace(style->objectPlace, words, count, size); break; }
    case PropertyObjectFitProperty: style->objectFit = (enum ObjectFit)CHOOSE(value, FitFill, "fill", "contain", "cover", "none", "scale-down"); break;
    case PropertyAspectRatio: style->ratio = readRatio(value); break;
    case PropertyMargin: setSides(style->margin, value, size); break;
    case PropertyMarginBlock: setTwoSides(style->margin, SideTop, SideBottom, value, size); break;
    case PropertyMarginInline: setTwoSides(style->margin, SideLeft, SideRight, value, size); break;
    case PropertyPadding: setSides(style->padding, value, size); break;
    case PropertyPaddingBlock: setTwoSides(style->padding, SideTop, SideBottom, value, size); break;
    case PropertyPaddingInline: setTwoSides(style->padding, SideLeft, SideRight, value, size); break;
    case PropertyInset: setSides(style->offsets, value, size); break;
    case PropertyInsetInline: setTwoSides(style->offsets, SideLeft, SideRight, value, size); break;
    case PropertyInsetBlock: setTwoSides(style->offsets, SideTop, SideBottom, value, size); break;
    case PropertyMarginTop: case PropertyMarginRight: case PropertyMarginBottom: case PropertyMarginLeft: readLength(value, size, &style->margin[property - PropertyMarginTop]); break;
    case PropertyPaddingTop: case PropertyPaddingRight: case PropertyPaddingBottom: case PropertyPaddingLeft: readLength(value, size, &style->padding[property - PropertyPaddingTop]); break;
    case PropertyTop: case PropertyRight: case PropertyBottom: case PropertyLeft: readLength(value, size, &style->offsets[property - PropertyTop]); break;
    case PropertyBorder: setEdges(style->borders, 4, value, size); break;
    case PropertyBorderTop: case PropertyBorderRight: case PropertyBorderBottom: case PropertyBorderLeft: setEdges(&style->borders[property - PropertyBorderTop], 1, value, size); break;
    case PropertyBorderWidth: case PropertyBorderStyle: case PropertyBorderColor: setEdgeWords(style->borders, value, size); break;
    case PropertyBorderTopWidth: case PropertyBorderRightWidth: case PropertyBorderBottomWidth: case PropertyBorderLeftWidth: setEdgeWord(&style->borders[property - PropertyBorderTopWidth], value, size); break;
    case PropertyBorderTopColor: case PropertyBorderRightColor: case PropertyBorderBottomColor: case PropertyBorderLeftColor: setEdgeWord(&style->borders[property - PropertyBorderTopColor], value, size); break;
    case PropertyBorderTopStyle: case PropertyBorderRightStyle: case PropertyBorderBottomStyle: case PropertyBorderLeftStyle: setEdgeWord(&style->borders[property - PropertyBorderTopStyle], value, size); break;
    case PropertyBorderRadius: readCorners(style->radius, style->radiusDown, value, size); break;
    case PropertyBorderTopLeftRadius: case PropertyBorderTopRightRadius: case PropertyBorderBottomRightRadius: case PropertyBorderBottomLeftRadius: {
        char *words[WORD_LIMIT];
        int count = splitWords(value, words, 0), corner = (int)(property - PropertyBorderTopLeftRadius);
        if (count) { readLength(words[0], size, &style->radius[corner]); readLength(words[count > 1], size, &style->radiusDown[corner]); }
        break;
    }
    case PropertyWidth: readLength(value, size, &style->width); break;
    case PropertyHeight: readLength(value, size, &style->height); break;
    case PropertyMinWidth: readLength(value, size, &style->leastWidth); break;
    case PropertyMaxWidth: readLength(value, size, &style->mostWidth); break;
    case PropertyMinHeight: readLength(value, size, &style->leastHeight); break;
    case PropertyMaxHeight: readLength(value, size, &style->mostHeight); break;
    case PropertyBoxSizing: style->isBorderBox = strcmp(value, "border-box") == 0; break;
    case PropertyOverflowX: style->cutsAcross = strcmp(value, "visible") != 0; break;
    case PropertyOverflow: case PropertyOverflowY: {
        const char *last = strrchr(value, ' ');     // the second is that of what is too high
        last = last ? last + 1 : value;
        style->overflow = isAmong(last, "hidden clip") ? OVERFLOW_HIDDEN : isAmong(last, "auto scroll overlay") ? OVERFLOW_SCROLLED : 0;
        break;
    }
    case PropertyAppearance: style->hasOwnLook = strcmp(value, "none") == 0; break;
    case PropertyFloat: style->floating = isAmong(value, "left inline-start") ? FloatLeft : isAmong(value, "right inline-end") ? FloatRight : FloatNone; break;
    case PropertyClear: style->clear = strcmp(value, "both") == 0 ? CLEAR_LEFT | CLEAR_RIGHT : isAmong(value, "left inline-start") ? CLEAR_LEFT : isAmong(value, "right inline-end") ? CLEAR_RIGHT : 0; break;
    case PropertyZIndex: style->hasLevel = strcmp(value, "auto") != 0; { double level = strtod(value, NULL); style->level = level > 1e9 ? 1000000000 : level > -1e9 ? (int)level : level < 0 ? -1000000000 : 0; } break;
    case PropertyIsolation: style->isIsolated = strcmp(value, "isolate") == 0; break;
    case PropertyPointerEvents: style->isPassed = strcmp(value, "none") == 0; break;
    case PropertyTransition: case PropertyTransitionProperty: case PropertyTransitionDuration: case PropertyTransitionDelay: case PropertyTransitionEase: setMotions(&style->transitions, property, value); break;
    case PropertyAnimation: case PropertyAnimationName: case PropertyAnimationDuration: case PropertyAnimationDelay: case PropertyAnimationEase: case PropertyAnimationTimes: case PropertyAnimationDirection: case PropertyAnimationFill: case PropertyAnimationState: setMotions(&style->animations, property, value); break;
    case PropertyTranslate: case PropertyRotate: case PropertyScale: style->ownMoves[property - PropertyTranslate] = readOwnMove(property, value, size); break;
    case PropertyTransformOrigin: case PropertyPerspectiveOrigin: { char *words[WORD_LIMIT]; int count = splitWords(value, words, 0); setPlace(property == PropertyTransformOrigin ? style->origin : style->eye, words, count > 2 ? 2 : count, size); break; }
    case PropertyPerspective: { Length length; style->perspective = readLength(value, size, &length) && !length.isAuto ? length.pixels : 0; break; }
    case PropertyTransform: style->ownMoves[3] = readMoves(value, size); style->turn = strcmp(value, "none") == 0 ? NULL : copyToPool(sheet.pool, value, strlen(value)); break;
    case PropertyStopColor: if (readColor(value, &color)) style->stopColor = color; else if (isSameWord(value, "currentcolor")) style->stopColor = style->color; break;
    case PropertyStopOpacity: style->stopOpacity = readShare(value, 1); break;
    case PropertyClipPath: style->cut = nameInAddress(value); style->clipShape = readClipShape(value, size); break;
    case PropertyFilter: style->filter = nameInAddress(value); style->filters[0] = readFilters(value, size); break;
    case PropertyBackdropFilter: style->filters[1] = readFilters(value, size); break;
    case PropertyMask: setBackdrops(&style->mask, NULL, 0, value, size, &noMask); break;
    case PropertyMaskImage: case PropertyMaskSize: case PropertyMaskPosition: case PropertyMaskRepeat: case PropertyMaskClip: case PropertyMaskOrigin: case PropertyMaskComposite: {
        static const enum Property alike[] = { PropertyBackgroundImage, PropertyBackgroundSize, PropertyBackgroundPosition, PropertyBackgroundRepeat, PropertyBackgroundClip, PropertyBackgroundOrigin, PropertyMaskComposite };
        changeBackdrops(&style->mask, alike[property - PropertyMaskImage], value, size, &noMask);
        break;
    }
    case PropertyBoxShadow: style->shadows = readShadows(value, size); break;
    case PropertyTextShadow: style->textShadows = readShadows(value, size); break;
    case PropertyOutline: setEdges(&style->outline, 1, value, size); break;
    case PropertyOutlineWidth: case PropertyOutlineStyle: case PropertyOutlineColor: setEdgeWord(&style->outline, value, size); break;
    case PropertyOutlineOffset: { Length offset; if (readLength(value, size, &offset)) style->outlineOffset = offset.pixels; break; }
    case PropertyContent: style->content = copyToPool(sheet.pool, value, strlen(value)); break;
    case PropertyBorderCollapse: style->collapsesBorders = strcmp(value, "collapse") == 0; break;
    case PropertyBorderSpacing: { Length across = { 0, 0, 0 }, down = across; setTwoLengths(&across, &down, value, size); style->spacing[0] = across.pixels; style->spacing[1] = down.pixels; break; }
    case PropertyFlexDirection: case PropertyFlexWrap: case PropertyFlexFlow: setFlow(style, value); break;
    case PropertyFlex: setFlex(style, value); break;
    case PropertyFlexGrow: style->grow = strtod(value, NULL); break;
    case PropertyFlexShrink: style->shrink = strtod(value, NULL); break;
    case PropertyFlexBasis: readLength(value, size, &style->basis); break;
    case PropertyOrder: style->order = atoi(value); break;
    case PropertyJustifyContent: style->justifyContent = placeFor(value); break;
    case PropertyAlignContent: style->alignContent = placeFor(value); break;
    case PropertyPlaceContent: setTwoPlaces(&style->alignContent, &style->justifyContent, value); break;
    case PropertyJustifyItems: style->justifyItems = placeFor(value); break;
    case PropertyAlignItems: style->alignItems = placeFor(value); break;
    case PropertyPlaceItems: setTwoPlaces(&style->alignItems, &style->justifyItems, value); break;
    case PropertyJustifySelf: style->justifySelf = placeFor(value); break;
    case PropertyAlignSelf: style->alignSelf = placeFor(value); break;
    case PropertyPlaceSelf: setTwoPlaces(&style->alignSelf, &style->justifySelf, value); break;
    case PropertyGap: case PropertyGridGap: setTwoLengths(&style->gap[1], &style->gap[0], value, size); break;
    case PropertyColumnGap: case PropertyGridColumnGap: readLength(value, size, &style->gap[0]); break;
    case PropertyRowGap: case PropertyGridRowGap: readLength(value, size, &style->gap[1]); break;
    case PropertyGridTemplate: setTemplate(style, value); break;
    case PropertyGridTemplateAreas: style->areas = strpbrk(value, "\"'") ? copyToPool(sheet.pool, value, strlen(value)) : NULL; break;
    case PropertyGridTemplateColumns: setTracks(&style->columns, value, size); break;
    case PropertyGridTemplateRows: setTracks(&style->rows, value, size); break;
    case PropertyGridArea: setArea(style, value); break;
    case PropertyGridColumn: setLines(&style->columnLines, value); break;
    case PropertyGridRow: setLines(&style->rowLines, value); break;
    case PropertyGridColumnStart: case PropertyGridColumnEnd: setLine(&style->columnLines, value, property == PropertyGridColumnEnd); break;
    case PropertyGridRowStart: case PropertyGridRowEnd: setLine(&style->rowLines, value, property == PropertyGridRowEnd); break;
    case PropertyOpacity: if (readAmount(value, size, &amount)) style->opacity = amount.percent != 0 ? amount.percent / 100 : amount.number; break;
    default: break;
    }
}

// MARK: - Reading a sheet

static char *withoutNotes(char *value) {
    char *to = value;
    for (const char *from = value, *end = value + strlen(value); from < end;) {
        const char *next = from[0] == '/' && from[1] == '*' ? skipPiece(from, end) : *from == '"' || *from == '\'' ? skipPiece(from, end) : from + 1;
        if (*from == '/' && from[1] == '*') *to++ = ' ';
        else { memmove(to, from, (size_t)(next - from)); to += next - from; }
        from = next;
    }
    *to = 0;
    return value;
}

static Declaration *readDeclarations(const char *from, const char *end) {
    Declaration *first = NULL, **place = &first;
    while (from < end) {
        from = skipBlanks(from, end);
        const char *stop = findOutside(from, end, ";"), *colon = from;
        while (colon < stop && *colon != ':') colon++;
        if (colon < stop) {
            const char *nameEnd = colon, *value = skipBlanks(colon + 1, stop), *valueEnd = stop;
            while (nameEnd > from && isBlank(nameEnd[-1])) nameEnd--;
            while (valueEnd > value && isBlank(valueEnd[-1])) valueEnd--;
            int isImportant = 0;
            const char *mark = findOutside(value, valueEnd, "!");
            if (mark < valueEnd) {
                isImportant = 1;
                valueEnd = mark;
                while (valueEnd > value && isBlank(valueEnd[-1])) valueEnd--;
            }
            int isCustom = nameEnd - from > 2 && from[0] == '-' && from[1] == '-';
            const char *name = isCustom ? nameIn(sheet.document, from, (size_t)(nameEnd - from)) : smallCopy(from, nameEnd);
            for (size_t alias = 0; alias < sizeof aliases / sizeof aliases[0]; alias++) if (name[0] == aliases[alias].name[0] && strcmp(name, aliases[alias].name) == 0) name = aliases[alias].usual;
            int property = 0;
            while (property < PropertyCount && (name[0] != properties[property].name[0] || strcmp(name, properties[property].name) != 0)) property++;
            if ((isCustom || property < PropertyCount) && (valueEnd > value || isCustom)) {
                Declaration *declaration = *place = take(sizeof *declaration);
                declaration->property = isCustom ? PropertyCustom : (enum Property)property;
                declaration->name = name;
                declaration->base = sheet.base;
                declaration->isImportant = isImportant;
                // Words of CSS are the same in capitals; names of its variables are not.
                int keepsCase = isCustom || declaration->property == PropertyContent || strncmp(name, "grid", 4) == 0 || findOutside(value, valueEnd, "-") < valueEnd || memchr(value, '(', (size_t)(valueEnd - value)) != NULL;
                declaration->value = withoutNotes(keepsCase ? copyToPool(sheet.pool, value, (size_t)(valueEnd - value)) : smallCopy(value, valueEnd));
                declaration->hasVariables = strstr(declaration->value, "var(") != NULL;
                declaration->isWord = isAmong(declaration->value, "inherit initial unset revert revert-layer");
                place = &declaration->next;
            }
        }
        from = stop + 1;
    }
    return first;
}

static int mediaPartHolds(const char *from, const char *end) {
    from = skipBlanks(from, end);
    while (end > from && isBlank(end[-1])) end--;
    char *text = smallCopy(from, end);
    if (*text == '(' && skipPiece(from, end) == end && (text[1] == '(' || strncmp(text + 1, "not", 3) == 0)) return mediaPartHolds(from + 1, end - 1);
    if (*text != '(') return isAmong(text, "all screen");
    text[strlen(text) - 1] = 0;
    text++;
    char *colon = strchr(text, ':'), *compare = strpbrk(text, "<>=");
    Length limit;
    if (colon) {
        char *value = colon + 1;
        while (isBlank(*value)) value++;
        *colon = 0;
        for (char *last = colon; last > text && isBlank(last[-1]);) *--last = 0;
        if (isAmong(text, "min-width max-width min-height max-height min-device-width max-device-width")) {
            double size = strstr(text, "width") ? sheet.width : sheet.height;
            return readLength(value, 16, &limit) && (text[1] == 'i' ? size >= limit.pixels : size <= limit.pixels);
        }
        if (strcmp(text, "orientation") == 0) return (strcmp(value, "landscape") == 0) == (sheet.width >= sheet.height);
        return isAmong(text, "prefers-color-scheme hover any-hover pointer any-pointer prefers-reduced-motion scripting") && isAmong(value, sheet.document->hasMovement ? "light hover fine no-preference none" : "light hover fine reduce none") && !(strcmp(value, "none") == 0 && !strstr(text, "scripting"));
    }
    if (compare && !strpbrk(compare + 1 + (compare[1] == '='), "<>=")) { // width >= 600px, or the other way round
        int orEqual = compare[1] == '=', isMore = *compare == '>';
        char *right = compare + 1 + orEqual;
        *compare = 0;
        double size = strstr(text, "height") || strstr(right, "height") ? sheet.height : sheet.width;
        int isRight = strstr(right, "width") || strstr(right, "height");
        if (!readLength(isRight ? text : right, 16, &limit)) return 0;
        if (isRight) isMore = !isMore;
        return isMore ? size > limit.pixels || (orEqual && size == limit.pixels) : size < limit.pixels || (orEqual && size == limit.pixels);
    }
    if (compare) { // 400px <= width <= 700px
        double low, high;
        low = strtod(text, NULL);
        char *last = compare;
        for (char *next = compare; (next = strpbrk(next + 1, "<>="));) last = next;
        high = strtod(last + 1, NULL);
        double unit = strstr(last, "em") ? 16 : 1, size = strstr(text, "height") ? sheet.height : sheet.width;
        return *compare == '<' ? size >= low * unit && size <= high * unit : size <= low * unit && size >= high * unit;
    }
    return isAmong(text, "width height color hover pointer");
}

static int mediaHolds(const char *from, const char *end) {
    from = skipBlanks(from, end);
    if (from == end) return 1;
    while (from < end) {
        const char *comma = findOutside(from, end, ",");
        int holds = 1, isNegated = 0, isEither = 0;
        for (const char *place = skipBlanks(from, comma); place < comma; place = skipBlanks(place, comma)) {
            const char *next = place;
            while (next < comma && !isBlank(*next)) next = skipPiece(next, comma);
            size_t length = (size_t)(next - place);
            char *word = smallCopy(place, next);
            if (length == 3 && strcmp(word, "not") == 0) isNegated = 1;
            else if (length == 2 && strcmp(word, "or") == 0) isEither = 1;
            else if (strcmp(word, "and") != 0 && strcmp(word, "only") != 0) { int part = mediaPartHolds(place, next); holds = isEither ? holds || part : holds && part; }
            place = next;
        }
        if (holds != isNegated) return 1;
        from = comma + 1;
    }
    return 0;
}

#define IMPORT_DEPTH 5

void findImports(Document *document, SheetSource *sheet) {
    const char *from = sheet->text, *end = from + strlen(from), *base = sheet->address ? sheet->address : document->address;
    sheet->hasImports = 1;
    while (from && base && sheet->depth < IMPORT_DEPTH && (from = skipBlanks(from, end)) < end) {
        if (*from == ';') { from++; continue; }
        if (strncmp(from, "@charset", 8) != 0 && strncmp(from, "@layer", 6) != 0 && strncmp(from, "@import", 7) != 0) return;   // they come first or not at all
        const char *stop = findOutside(from, end, ";{"), *what = skipBlanks(from + 7, stop);
        if (stop < end && *stop == '{') return;
        if (from[1] == 'i') {
            const char *to = what, *start = what, *last;
            char address[2300], *reference;
            while (to < stop && !isBlank(*to)) { to = skipPiece(to, stop); if (to[-1] == ')' || to[-1] == '"' || to[-1] == '\'') break; }
            last = to;
            if (strncmp(start, "url(", 4) == 0) { start = skipBlanks(start + 4, to); last = to - 1; while (last > start && isBlank(last[-1])) last--; }
            if (last - start >= 2 && (*start == '"' || *start == '\'')) { start++; last--; }
            reference = copyToPool(&document->pool, start, (size_t)(last > start ? last - start : 0));
            // "layer(name)" and "supports(...)" may be in front of when it is meant.
            for (to = skipBlanks(to, stop); strncmp(to, "layer", 5) == 0 || strncmp(to, "supports", 8) == 0; to = skipBlanks(to, stop)) while (to < stop && !isBlank(*to)) to = skipPiece(to, stop);
            if (*reference && resolveAddress(base, reference, address, sizeof address)) {
                SheetSource *added = takeFromPool(&document->pool, sizeof *added), **place = &document->sheets;
                added->address = copyToPool(&document->pool, address, strlen(address));
                added->media = to < stop ? copyToPool(&document->pool, to, (size_t)(stop - to)) : NULL;
                added->depth = sheet->depth + 1;
                while (*place != sheet) place = &(*place)->next;
                added->next = sheet;
                *place = added;
            }
        }
        from = stop;
    }
}

int mediaQueryHolds(const char *query) { return mediaHolds(query, query + strlen(query)); }

double widthFromSizes(const char *sizes) {
    for (const char *from = sizes, *end = sizes ? sizes + strlen(sizes) : NULL; from && from < end;) {
        const char *comma = findOutside(from, end, ","), *last = comma, *start;
        while (last > from && isBlank(last[-1])) last--;
        // The length comes last; what is in front of it says when it is meant.
        for (start = from = skipBlanks(from, last); start < last;) { const char *next = start; while (next < last && !isBlank(*next)) next = skipPiece(next, last); if (next >= last) break; start = skipBlanks(next, last); }
        Length length;
        if (start < last && readLength(smallCopy(start, last), 16, &length) && !length.isAuto && (start == from || mediaHolds(from, start))) return pixelsOf(length, sheet.width);
        from = comma + 1;
    }
    return sheet.width;
}

// Those for which a rule without a name to be found by is: as its last part says. More of them than this are for all.
#define KEYLESS_LIMIT 40
static struct { const Selector *list[KEYLESS_LIMIT]; int count; } keyless;

static Mention **mentionsOf(const char *name) { uintptr_t number = (uintptr_t)name >> 4; return &sheet.mentions[(number ^ number >> 7) % MENTION_BUCKETS]; }

static void addMention(const char *name, const char *key, const Selector *subject, unsigned kind) {
    Mention **bucket = mentionsOf(name);
    for (Mention *mention = *bucket; mention; mention = mention->next) if (mention->name == name && mention->key == key && (key || mention->selector == subject)) { mention->kinds |= kind; return; }
    Mention *mention = take(sizeof *mention);
    *mention = (Mention){ name, key, subject, kind, *bucket };
    *bucket = mention;
}

static const char *askedName(const char *text) { const char *name = nameIn(sheet.document, text, strlen(text)); nameOf(name)->isAsked = 1; return name; }

// Notes all names a selector asks about. `kind`: where the elements the rule is for are from the one the last part of it is about.
static void addMentions(const Selector *selector, const char *key, const Selector *subject, unsigned kind) {
    for (; selector; selector = selector->before) {
        for (int index = 0; index < selector->classCount; index++) addMention(selector->classes[index], key, subject, kind);
        if (selector->identity) addMention(selector->identity, key, subject, kind);
        for (const Test *test = selector->tests; test; test = test->next) switch (test->kind) {
        case TestLink: addMention(askedName("href"), key, subject, kind); break;
        case TestEmpty: addMention(sheet.nameEmpty, key, subject, kind); break;
        case TestNth: case TestNthLast: addMention(sheet.namePlace, key, subject, kind); break;
        case TestChecked: addMention(askedName("checked"), key, subject, kind); break;
        case TestDisabled: case TestEnabled: addMention(askedName("disabled"), key, subject, kind | REACHES_BELOW); break;    // of a fieldset it goes for what is in it
        case TestRequired: addMention(askedName("required"), key, subject, kind); break;
        case TestReadOnly: addMention(askedName("readonly"), key, subject, kind); addMention(askedName("disabled"), key, subject, kind | REACHES_BELOW); break;
        case TestAny: case TestNone: for (const SelectorList *one = test->list; one; one = one->next) addMentions(one->selector, key, subject, kind); break;
        default: if (test->name) addMention(test->name, key, subject, kind); break;
        }
        if (!selector->before) return;
        int isBeside = selector->relation == '+' || selector->relation == '~';
        if (isBeside) addMention(sheet.namePlace, key, subject, kind);     // others may come between them
        kind = isBeside ? REACHES_BESIDE : REACHES_BELOW;
    }
}

static unsigned bitOf(const char *name) { uint32_t number = (uint32_t)((uintptr_t)name >> 4) * 2654435761u; return number >> 24; }

// Names that elements around the one it is for must have. Whether they do is quickly seen from a few bits.
static void noteNeeded(Rule *rule) {
    for (const Selector *part = rule->selector; part->before; part = part->before) {
        const Selector *around = part->before;
        if (part->relation == '+' || part->relation == '~') continue;      // that one is beside it
        const char *name = around->identity ? around->identity : around->classCount ? around->classes[0] : around->name;
        if (name && rule->neededCount < NEEDED_LIMIT) rule->needed[rule->neededCount++] = (uint8_t)bitOf(name);
    }
}

static void addRules(const char *from, const char *end, Declaration *declarations) {
    if (!declarations) return;
    for (SelectorList *one = readSelectors(from, end); one; one = one->next) {
        Rule *rule = take(sizeof *rule);
        const Selector *selector = one->selector;
        const char *key = selector->identity ? selector->identity : selector->classCount ? selector->classes[0] : selector->name;
        Rule **bucket = key ? bucketOf(key) : &sheet.others;
        rule->key = key;
        // Keep mutation bookkeeping keyless; only candidate lookup uses an equality pair.
        if (!key) for (const Test *test = selector->tests; test; test = test->next) {
            if (test->kind != TestEqual || strcmp(test->name, "type") == 0) continue;
            bucket = attributeBucket(test->name, test->value);
            rule->key = test->name;
            sheet.hasAttributeRules = 1;
            break;
        }
        rule->selector = one->selector;
        rule->declarations = declarations;
        rule->weight = one->weight + (sheet.isUsual ? 0 : 0x1000000);
        rule->source = sheet.source;
        rule->condition = sheet.condition;
        rule->number = sheet.ruleCount++;
        addMentions(selector, key, selector, REACHES_OWN);
        noteNeeded(rule);
        if (sheet.round) { if (key) nameOf(key)->mark = sheet.round; else if (keyless.count < KEYLESS_LIMIT) keyless.list[keyless.count++] = selector; else sheet.hasAnyKey = 1; }
        rule->next = *bucket;
        *bucket = rule;
    }
}

// @font-face: a family, for some weights and letters, and where it is.
static void readFontFace(const char *from, const char *end) {
    WebFont font = { .leastWeight = 400, .mostWeight = 400 };
    unsigned ranges[64][2];
    for (; from < end; from = findOutside(from, end, ";") + 1) {
        const char *stop = findOutside(from = skipBlanks(from, end), end, ";"), *colon = findOutside(from, stop, ":");
        if (colon == stop) continue;
        char name[32], *value = withoutNotes(copyToPool(sheet.pool, skipBlanks(colon + 1, stop), (size_t)(stop - skipBlanks(colon + 1, stop))));
        size_t length = strcspn(from, ": \t\n\r");
        snprintf(name, sizeof name, "%.*s", (int)(length < 31 ? length : 31), from);
        for (size_t last = strlen(value); last && isBlank(value[last - 1]);) value[--last] = 0;
        if (isSameWord(name, "font-family")) {
            char *family = value;
            for (; *family == '"' || *family == '\''; family++) {}
            for (size_t last = strlen(family); last && (family[last - 1] == '"' || family[last - 1] == '\''); ) family[--last] = 0;
            for (char *letter = family; *letter; letter++) *letter = (char)tolower((unsigned char)*letter);
            font.family = family;
        } else if (isSameWord(name, "font-weight")) {
            char *words[WORD_LIMIT];
            int count = splitWords(value, words, 0);
            if (count) { font.leastWeight = weightFor(words[0], 400); font.mostWeight = weightFor(words[count > 1], 400); if (count < 2) font.mostWeight = font.leastWeight; }
        } else if (isSameWord(name, "font-style")) font.isItalic = strncmp(value, "normal", 6) != 0;
        else if (isSameWord(name, "src")) {
            font.addressCount = 0;
            for (const char *at = value, *last = value + strlen(value); at < last; at = findOutside(at, last, ",") + 1) {
                const char *part = firstPart(at = skipBlanks(at, last)), *address = NULL, *format = strstr(part, "format(");
                char *words[WORD_LIMIT], whole[2300];
                if (splitWords(part, words, 0)) address = addressIn(words[0]);
                if (!address || font.addressCount == FONT_ADDRESS_LIMIT || (format ? strstr(format, "svg") || strstr(format, "embedded") : strstr(address, ".eot") || strstr(address, ".svg"))) continue;
                if (strstr(address, ".eot")) continue;
                const char *base = sheet.base ? sheet.base : sheet.document->address;
                if (strncmp(address, "data:", 5) == 0 || !base) font.addresses[font.addressCount++] = copyToPool(sheet.pool, address, strlen(address));
                else if (resolveAddress(base, address, whole, sizeof whole)) font.addresses[font.addressCount++] = copyToPool(sheet.pool, whole, strlen(whole));
            }
        } else if (isSameWord(name, "unicode-range")) {
            for (const char *at = value; at && *at && font.rangeCount < 64;) {
                while (*at && *at != '+') at++;
                if (!*at) break;
                char *next;
                const char *digits = at + 1;
                size_t known = strspn(digits, "0123456789abcdefABCDEF"), open = strspn(digits + known, "?");
                unsigned first = (unsigned)strtoul(digits, &next, 16), last = first;
                if (open) { first <<= open * 4; last = first | ((1u << open * 4) - 1); at = digits + known + open; }
                else { at = next; if (*at == '-') { last = (unsigned)strtoul(at + 1, &next, 16); at = next; } }
                ranges[font.rangeCount][0] = first; ranges[font.rangeCount++][1] = last;
            }
        }
    }
    Document *document = sheet.document;
    if (!font.family || !font.addressCount) return;
    WebFont **place = &document->fonts;
    for (; *place; place = &(*place)->next) { // sheets are read again when there are others
        const WebFont *known = *place;
        if (strcmp(known->family, font.family) == 0 && known->leastWeight == font.leastWeight && known->isItalic == font.isItalic && known->rangeCount == font.rangeCount && strcmp(known->addresses[0], font.addresses[0]) == 0) return;
    }
    *place = takeFromPool(&document->pool, sizeof font);
    font.family = copyToPool(&document->pool, font.family, strlen(font.family));
    for (int index = 0; index < font.addressCount; index++) font.addresses[index] = copyToPool(&document->pool, font.addresses[index], strlen(font.addresses[index]));
    if (font.rangeCount) { font.ranges = takeFromPool(&document->pool, (size_t)font.rangeCount * sizeof *font.ranges); memcpy(font.ranges, ranges, (size_t)font.rangeCount * sizeof *font.ranges); }
    **place = font;
    document->fontChange++;
}

static void readSheet(const char *from, const char *end, int depth) {
    while ((from = skipBlanks(from, end)) < end) {
        if (*from == '}' || *from == ';') { from++; continue; }
        if (strncmp(from, "<!--", 4) == 0) { from += 4; continue; }
        if (strncmp(from, "-->", 3) == 0 || strncmp(from, "]]>", 3) == 0) { from += 3; continue; }
        if (strncmp(from, "<![CDATA[", 9) == 0) { from += 9; continue; }
        const char *open = findOutside(from, end, *from == '@' ? "{;" : "{");
        if (open == end) return;
        if (*open == ';') { from = open + 1; continue; }
        const char *close = skipPiece(open, end), *inside = open + 1, *last = close[-1] == '}' && close - 1 >= inside ? close - 1 : close;
        if (*from == '@') {
            int isMedia = strncmp(from, "@media", 6) == 0, isSupports = strncmp(from, "@supports", 9) == 0, isLayer = strncmp(from, "@layer", 6) == 0;
            const char *condition = from + 9;
            if (isSupports) while (condition < open && isBlank(*condition)) condition++;
            const char *keyframes = strncmp(from, "@keyframes", 10) == 0 ? from + 10 : strncmp(from, "@-webkit-keyframes", 18) == 0 ? from + 18 : NULL;
            if (keyframes) {
                Frames *frames = take(sizeof *frames);
                const char *name = skipBlanks(keyframes, open), *to = open;
                while (to > name && isBlank(to[-1])) to--;
                if (to - name >= 2 && (*name == '"' || *name == '\'')) { name++; to--; }
                *frames = (Frames){ copyToPool(sheet.pool, name, (size_t)(to > name ? to - name : 0)), NULL, sheet.frames };
                sheet.frames = frames;
                for (const char *at = inside; (at = skipBlanks(at, last)) < last;) {
                    const char *begin = findOutside(at, last, "{");
                    if (begin == last) break;
                    const char *stop = skipPiece(begin, last);
                    const Declaration *declarations = readDeclarations(begin + 1, stop > begin + 1 && stop[-1] == '}' ? stop - 1 : stop);
                    for (const char *part = at; part < begin;) { // several places can have the same
                        const char *comma = findOutside(part, begin, ",");
                        const char *word = smallCopy(skipBlanks(part, comma), comma);
                        double place = strncmp(word, "from", 4) == 0 ? 0 : strncmp(word, "to", 2) == 0 ? 1 : strtod(word, NULL) / 100;
                        Frame *frame = take(sizeof *frame), **where = &frames->first;
                        while (*where && (*where)->place <= place) where = &(*where)->next;
                        *frame = (Frame){ place, declarations, *where };
                        *where = frame;
                        part = comma + 1;
                    }
                    at = stop;
                }
            } else if (strncmp(from, "@container", 10) == 0 && depth < 16) {
                const char *text = skipBlanks(from + 10, open), *to = text;
                Condition *condition = take(sizeof *condition);
                while (to < open && !isBlank(*to) && *to != '(') to++;
                int isNamed = *text != '(' && *to != '(' && !isAmong(smallCopy(text, to), "not");
                *condition = (Condition){ .name = isNamed ? copyToPool(sheet.pool, text, (size_t)(to - text)) : NULL, .outer = sheet.condition };
                if (isNamed) text = skipBlanks(to, open);
                condition->text = copyToPool(sheet.pool, text, (size_t)(open - text));
                const Condition *outer = sheet.condition;
                sheet.condition = condition;
                readSheet(inside, last, depth + 1);
                sheet.condition = outer;
            } else if (strncmp(from, "@font-face", 10) == 0 && !sheet.isUsual) readFontFace(inside, last);
            else if (depth < 16 && (isLayer || (isMedia && mediaHolds(from + 6, open)) || (isSupports && strncmp(condition, "not", 3) != 0))) readSheet(inside, last, depth + 1);
        } else {
            // Rules inside a rule are left out of it.
            const char *nested = findOutside(inside, last, "{");
            if (nested < last) { while (nested > inside && nested[-1] != ';') nested--; }
            addRules(from, open, readDeclarations(inside, nested));
        }
        from = close;
    }
}

// MARK: - The style of an element

typedef struct { const Declaration *declaration; int64_t order; int weight, place; } Found;
static Found *found;
static int foundCount, foundGenerated;      // the latter: a bit for each kind there are rules for

static void addFound(const Declaration *declarations, int weight, int64_t order) {
    for (const Declaration *declaration = declarations; declaration; declaration = declaration->next) {
        found = growList(found, foundCount, sizeof *found);
        found[foundCount] = (Found){ declaration, order, weight + (declaration->isImportant ? 0x10000000 : 0), foundCount };
        foundCount++;
    }
}

static int compareFound(const void *left, const void *right) {
    const Found *one = left, *other = right;
    if (one->weight != other->weight) return one->weight < other->weight ? -1 : 1;
    if (one->order != other->order) return one->order < other->order ? -1 : 1;
    return one->place < other->place ? -1 : 1;
}

static int isNamedSo(const char *names, const char *name) {
    size_t length = strlen(name);
    for (const char *at = names; at && (at = strstr(at, name)); at += length) if ((at == names || isBlank(at[-1])) && (!at[length] || isBlank(at[length]))) return 1;
    return 0;
}

// The element a size in it goes by; NULL: the window.
static const Node *containerOf(const Node *node, int isGenerated, const char *name) {
    for (const Node *around = isGenerated ? node : node ? node->parent : NULL; around; around = around->parent)
        if (around->style && around->style->isContainer && (!name || (around->style->containerName && isNamedSo(around->style->containerName, name)))) return around;
    return NULL;
}

static int conditionHolds(const Condition *asked, const Node *node, int isGenerated) {
    for (; asked; asked = asked->outer) {
        Condition *condition = (Condition *)asked;
        const Node *container = containerOf(node, isGenerated, condition->name);
        if (!container) return 0;
        double width = container->roomWidth > 0 ? container->roomWidth / container->style->zoom : sheet.width, height = container->roomHeight > 0 ? container->roomHeight / container->style->zoom : sheet.height;
        if (condition->node != container || condition->width != width || condition->height != height) {
            double windowWidth = sheet.width, windowHeight = sheet.height;
            sheet.width = width; sheet.height = height;
            condition->holds = mediaHolds(condition->text, condition->text + strlen(condition->text));
            sheet.width = windowWidth; sheet.height = windowHeight;
            condition->node = container; condition->width = width; condition->height = height;
        }
        if (!condition->holds) return 0;
    }
    return 1;
}

// Those in the list that are for elements with this name, class or id.
static void findRules(const Node *node, const Rule *rule, const char *key, int generated) {
    for (; rule; rule = rule->next) {
        if (rule->key != key) continue;
        int isInside = 1;
        for (int index = 0; index < rule->neededCount; index++) isInside &= node->around[rule->needed[index] >> 5] >> (rule->needed[index] & 31) & 1;
        if (!isInside || (generated && rule->selector->generated != generated) || !matches(node, rule->selector)) continue;
        if (rule->condition && !conditionHolds(rule->condition, node, generated)) continue;
        if (rule->selector->generated == generated) addFound(rule->declarations, rule->weight, rule->source ? (int64_t)rule->source->position << 32 | rule->number : rule->number);
        else foundGenerated |= rule->selector->generated;
    }
}

static void findAllRules(const Node *node, int generated) {
    foundCount = 0;
    findRules(node, sheet.others, NULL, generated);
    if (sheet.hasAttributeRules) for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next)
        findRules(node, *attributeBucket(attribute->name, attribute->value), attribute->name, generated);
    findRules(node, *bucketOf(node->name), node->name, generated);
    if (node->identity && node->identity != node->name) findRules(node, *bucketOf(node->identity), node->identity, generated);
    for (int index = 0; index < node->classCount; index++) {
        const char *name = node->classes[index];
        int isNew = name != node->name && name != node->identity;
        for (int earlier = 0; earlier < index; earlier++) if (node->classes[earlier] == name) isNew = 0;
        if (isNew) findRules(node, *bucketOf(name), name, generated);
    }
}

// What an element is in, for those in it. It is found anew on the way down.
static void addAround(uint32_t bits[8], const Node *node) {
    unsigned bit = bitOf(node->name);
    bits[bit >> 5] |= 1u << (bit & 31);
    if (node->identity) { bit = bitOf(node->identity); bits[bit >> 5] |= 1u << (bit & 31); }
    for (int index = 0; index < node->classCount; index++) { bit = bitOf(node->classes[index]); bits[bit >> 5] |= 1u << (bit & 31); }
}
static void findAround(Node *node, int isKnown) { // isKnown: of its parent it was found on this way
    memset(node->around, 0, sizeof node->around);
    if (isKnown) { memcpy(node->around, node->parent->around, sizeof node->around); addAround(node->around, node->parent); return; }
    for (const Node *around = node->parent; around; around = around->parent) addAround(node->around, around);
}

static int isHint(const char *name) {
    static const char hints[] = "bgcolor color text align valign nowrap clear cellspacing border width height size face type "
        "fill fill-opacity fill-rule clip-rule stroke stroke-opacity stroke-width stroke-linecap stroke-linejoin stroke-miterlimit stroke-dasharray stroke-dashoffset text-anchor stop-color stop-opacity clip-path mask filter opacity transform display visibility overflow font font-size font-family font-weight font-style letter-spacing";
    Name *known = nameOf(name);
    if (!known->isHint) known->isHint = isAmong(name, hints) ? 1 : -1;
    return known->isHint > 0;
}

// What the attributes of old pages say about looks: more than the usual, less than a style sheet.
static void addHints(const Node *node) {
    Buffer text = { 0 };
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) {
        const char *name = attribute->name, *value = attribute->value, *property = NULL, *before = "", *after = "";
        if (!isHint(name) || (!*value && strcmp(name, "nowrap") != 0)) continue;
        size_t digits = strspn(value, "0123456789"), hexadecimal = strspn(value, "0123456789abcdefABCDEF");
        if (node->isSvg) { // in a drawing most of it is said so
            static const char said[] = "fill fill-opacity fill-rule clip-rule stroke stroke-opacity stroke-width stroke-linecap stroke-linejoin stroke-miterlimit stroke-dasharray stroke-dashoffset text-anchor stop-color stop-opacity clip-path mask filter opacity transform color display visibility overflow font font-size font-family font-weight font-style letter-spacing";
            int isSize = strcmp(node->name, "svg") == 0 && isAmong(name, "width height") && !(node->parent && node->parent->isSvg);
            if (!isSize && !isAmong(name, said)) continue;
            property = name;
            if ((isSize || isAmong(name, "font-size letter-spacing")) && strspn(value, "0123456789.-") == strlen(value)) after = "px";
        } else        if (strcmp(name, "bgcolor") == 0 || (isAmong(name, "color text") && isAmong(node->name, "font body"))) {
            property = *name == 'b' ? "background-color" : "color";
            if (hexadecimal == 6 && !value[6]) before = "#";
        } else if (strcmp(name, "align") == 0 && isAmong(node->name, "img table")) {
            property = isSameWord(value, "center") ? "margin-left:auto;margin-right" : isAmong(value, "left right") ? "float" : NULL;
            if (isSameWord(value, "center")) value = "auto";
        } else if (strcmp(name, "align") == 0 && strcmp(node->name, "hr") != 0) {
            property = "text-align";
            if (isAmong(value, "center right middle") && strcmp(node->name, "caption") != 0) { before = "-webkit-"; if (*value == 'm') value = "center"; }
        }
        else if (strcmp(name, "valign") == 0) property = "vertical-align";
        else if (strcmp(name, "nowrap") == 0) { property = "white-space"; value = "nowrap"; }
        else if (strcmp(name, "clear") == 0 && strcmp(node->name, "br") == 0) { property = "clear"; if (isSameWord(value, "all")) value = "both"; }
        else if (strcmp(name, "cellspacing") == 0 && digits) { property = "border-spacing"; if (!value[digits]) after = "px"; }
        else if (strcmp(name, "border") == 0 && strcmp(node->name, "table") == 0 && *value != '0') { property = "border"; value = "1px solid #8a93a3"; }
        else if (isAmong(name, "width height") && digits && (isAmong(node->name, "table td th tr col hr") || isAmong(node->name, "img") || (strcmp(node->name, "input") == 0 && attributeOf(node, "type") && isSameWord(attributeOf(node, "type"), "image")))) {
            property = name;
            if (!value[digits]) after = "px";
        } else if (strcmp(name, "size") == 0 && strcmp(node->name, "font") == 0) {
            static const char *const sizes[] = { "x-small", "small", "medium", "large", "x-large", "xx-large", "xxx-large" };
            int size = *value == '+' || *value == '-' ? 3 + atoi(value) : atoi(value);
            property = "font-size";
            value = sizes[size < 1 ? 0 : size > 7 ? 6 : size - 1];
        } else if (strcmp(name, "face") == 0 && strcmp(node->name, "font") == 0) property = "font-family";
        else if (strcmp(name, "type") == 0 && isAmong(node->name, "ol ul li")) {
            property = "list-style-type";
            value = strcmp(value, "a") == 0 ? "lower-alpha" : strcmp(value, "A") == 0 ? "upper-alpha" : strcmp(value, "i") == 0 ? "lower-roman" : strcmp(value, "I") == 0 ? "upper-roman" : strcmp(value, "1") == 0 ? "decimal" : value;
        }
        if (!property || strpbrk(value, ";{}")) continue;
        const char *parts[] = { property, ":", before, value, after, ";" };
        for (int index = 0; index < 6; index++) addToBuffer(&text, parts[index], strlen(parts[index]));
    }
    if (isAmong(node->name, "td th")) { // some things are said about all cells at once
        const Node *row = node->parent, *table = row;
        while (table && strcmp(table->name, "table") != 0) table = table->parent;
        const char *padding = table ? attributeOf(table, "cellpadding") : NULL, *border = table ? attributeOf(table, "border") : NULL, *align = row ? attributeOf(row, "valign") : NULL;
        char written[64];
        if (padding && isdigit((unsigned char)*padding)) { snprintf(written, sizeof written, "padding:%dpx;", atoi(padding)); addToBuffer(&text, written, strlen(written)); }
        if (border && *border && *border != '0') addToBuffer(&text, "border:1px solid #8a93a3;", 25);
        if (align && isAmong(align, "top middle bottom baseline") && !attributeOf(node, "valign")) { snprintf(written, sizeof written, "vertical-align:%s;", align); addToBuffer(&text, written, strlen(written)); }
    }
    if (text.length) { const char *kept = copyToPool(sheet.pool, text.bytes, text.length); addFound(readDeclarations(kept, kept + text.length), 0xFFFFFF, 0); }
    freeBuffer(&text);
}

static CustomProperty *customSlot(const Customs *customs, const char *name) { // its own, or a free one
    unsigned place = (unsigned)((uintptr_t)name >> 4) * 2654435761u >> 8 & customs->mask;
    while (customs->slots[place].name && customs->slots[place].name != name) place = (place + 1) & customs->mask;
    return &customs->slots[place];
}

static const char *customValue(const Customs *customs, const char *name) {
    for (; customs; customs = customs->outer) { const CustomProperty *found = customSlot(customs, name); if (found->name) return found->value; }
    return NULL;
}

// Puts the values of variables in. 0 if there is one without a value.
static int fillVariables(const char *value, const Customs *customs, Buffer *filled, int depth) {
    const char *end = value + strlen(value);
    if (depth > 12 || filled->length > 65536) return 0;
    for (const char *place; (place = strstr(value, "var(")); value = place) {
        addToBuffer(filled, value, (size_t)(place - value));
        const char *close = skipPiece(place + 3, end), *from = skipBlanks(place + 4, close), *comma = findOutside(from, close - 1, ",");
        const char *known = customValue(customs, readName(&from, comma));
        size_t length = filled->length;
        if (!known || !fillVariables(known, customs, filled, depth + 1)) {
            if (comma >= close - 1) return 0;
            filled->length = length;
            const char *otherwise = skipBlanks(comma + 1, close - 1);
            if (!fillVariables(copyToPool(sheet.pool, otherwise, (size_t)(close - 1 - otherwise)), customs, filled, depth + 1)) return 0;
        }
        place = close;
    }
    addToBuffer(filled, value, (size_t)(end - value));
    return 1;
}

static void applyFound(Style *style, const Style *around, const Declaration *declaration) {
    sheet.base = declaration->base;
    if (!declaration->hasVariables) { apply(style, around, declaration->property, declaration->value, declaration->isWord); return; }
    Buffer filled = { 0 };
    if (fillVariables(declaration->value, style->customs, &filled, 0) && filled.length) {
        const char *value = filled.bytes;
        while (isBlank(*value)) value++;
        while (filled.length && isBlank(filled.bytes[filled.length - 1])) filled.bytes[--filled.length] = 0;
        if (*value) apply(style, around, declaration->property, value, isAmong(value, "inherit initial unset revert revert-layer"));
    }
    freeBuffer(&filled);
}

// What is in an element with a zoom gets larger lengths from around it.
static void zoomInherited(Style *style, double by) {
    style->zoom *= by;
    style->font.size = fmin(style->font.size * by, 400);
    style->lineHeight.pixels *= by; style->textIndent.pixels *= by;
    style->letterSpacing *= by; style->wordSpacing *= by;
    style->spacing[0] *= by; style->spacing[1] *= by;
    style->ruling.thickness *= by; style->ruling.offset *= by;
}

static double ownZoom(const Customs *customs) { // by the rules that were found
    double zoom = 1;
    for (int index = 0; index < foundCount; index++) {
        const Declaration *declaration = found[index].declaration;
        Buffer filled = { 0 };
        if (declaration->property != PropertyZoom) continue;
        if (!declaration->hasVariables || fillVariables(declaration->value, customs, &filled, 0)) {
            char *end;
            const char *value = declaration->hasVariables ? filled.length ? filled.bytes : "" : declaration->value;
            double number = strtod(value, &end);
            if (end == value) number = 1; else if (*end == '%') number /= 100;
            zoom = number > 0 ? fmin(number, 1000) : 1;
        }
        freeBuffer(&filled);
    }
    return zoom;
}

// The style that follows from the rules that were found.
static Style *makeStyle(const Style *around) {
    Style zoomed;
    Style *style = take(sizeof *style);
    memcpy(style, around, offsetof(Style, display));    // what it gets from around it is first in a style
    memcpy((char *)style + offsetof(Style, display), (const char *)&plainStyle + offsetof(Style, display), sizeof *style - offsetof(Style, display));
    if (foundCount > 32) qsort(found, (size_t)foundCount, sizeof *found, compareFound);
    else for (int index = 1; index < foundCount; index++) {
        Found one = found[index];
        int place = index;
        for (; place > 0 && compareFound(&found[place - 1], &one) > 0; place--) found[place] = found[place - 1];
        found[place] = one;
    }
    // Variables first, then the font's size, which other lengths depend on.
    int customCount = 0;
    for (int index = 0; index < foundCount; index++) customCount += found[index].declaration->property == PropertyCustom;
    if (customCount) {
        Customs *customs = take(sizeof *customs);
        customs->outer = style->customs;
        for (customs->mask = 3; customs->mask < (unsigned)customCount * 2; customs->mask = customs->mask * 2 + 1) {}
        customs->slots = take((customs->mask + 1) * sizeof *customs->slots);
        for (int index = 0; index < foundCount; index++) {
            const Declaration *declaration = found[index].declaration;
            if (declaration->property == PropertyCustom) *customSlot(customs, declaration->name) = (CustomProperty){ declaration->name, declaration->value };
        }
        style->customs = customs;
    }
    double zoom = ownZoom(style->customs);
    if (zoom != 1) {
        zoomed = *around;
        zoomInherited(&zoomed, zoom);
        zoomInherited(style, zoom);
        around = &zoomed;
    }
    zoomNow = style->zoom;
    for (int side = 0; side < 4; side++) style->borders[side].width *= zoomNow;
    style->outline.width *= zoomNow;
    for (int isRest = 0; isRest < 2; isRest++) for (int index = 0; index < foundCount; index++) {
        const Declaration *declaration = found[index].declaration;
        int isFont = declaration->property >= PropertyFont && declaration->property <= PropertyFontFamily;
        if (declaration->property != PropertyCustom && declaration->property != PropertyZoom && isFont != isRest) applyFound(style, around, declaration);
    }
    zoomNow = 1;
    if (style->display == DisplayInlineBlock || style->floating || style->position == PositionAbsolute || style->position == PositionFixed) { if (!style->hasOwnLines) style->decoration = 0; }
    if (style->hasOwnLines && style->decoration && !style->ruling.hasColor) { style->ruling.hasColor = 1; style->ruling.color = style->color; }
    if (style->ownMoves[0] || style->ownMoves[1] || style->ownMoves[2] || style->ownMoves[3]) joinMoves(style);
    if (style->cutsAcross && !style->overflow) style->overflow = OVERFLOW_HIDDEN;      // one way alone is not possible
    if (style->inside == InsideTable && style->alignsBlocks) { style->textAlign = AlignLeft; style->alignsBlocks = 0; }     // <center> is about the table, not what is in it
    return style;
}

// The same for an element without looks of its own: others beside it often have the same rules.
static Style *sharedStyle(const Style *around) {
    uint32_t hash = (uint32_t)((uintptr_t)around >> 4);
    for (int index = 0; index < foundCount; index++) hash = (hash ^ (uint32_t)((uintptr_t)found[index].declaration >> 4)) * 16777619u;
    struct Shared *shared = &sheet.shared[(hash ^ hash >> 15) % 256];
    if (shared->style && shared->around == around && shared->count == foundCount) {
        int same = 0;
        while (same < foundCount && shared->declarations[same] == found[same].declaration) same++;
        if (same == foundCount) return shared->style;
    }
    const Declaration **declarations = take((size_t)(foundCount + 1) * sizeof *declarations);
    int count = foundCount;
    for (int index = 0; index < count; index++) declarations[index] = found[index].declaration;
    Style *style = makeStyle(around);
    *shared = (struct Shared){ around, style, count, declarations };
    return style;
}

// The text of a `content`; NULL: there is to be nothing.
static const char *readContent(const char *value, const Node *node) {
    Buffer text = { 0 };
    if (!value || isAmong(value, "none normal")) return NULL;
    addToBuffer(&text, "", 0);
    for (const char *end = value + strlen(value); value < end && *value != '/';) {
        const char *next = skipPiece(value, end);
        if (*value == '"' || *value == '\'') {
            for (const char *from = value + 1; from < next - 1;) {
                if (*from != '\\') { addToBuffer(&text, from++, 1); continue; }
                unsigned character = 0;
                int digits = 0;
                for (from++; digits < 6 && from < next - 1 && isxdigit((unsigned char)*from); digits++, from++) character = character * 16 + (unsigned)(isdigit((unsigned char)*from) ? *from - '0' : (*from | 32) - 'a' + 10);
                if (digits) { addCharacter(&text, character && character < 0x110000 ? character : 0xFFFD); if (from < next - 1 && isBlank(*from)) from++; }
                else if (from < next - 1) addToBuffer(&text, from++, 1);
            }
        } else if (strncmp(value, "attr(", 5) == 0) {
            next = skipPiece(value + 4, end);
            const char *from = skipBlanks(value + 5, next), *found = attributeOf(node, readName(&from, next));
            if (found) addToBuffer(&text, found, strlen(found));
        }
        value = next;
    }
    const char *copy = copyToPool(sheet.pool, text.bytes, text.length);
    freeBuffer(&text);
    return copy;
}

// What the sheets put before (0) or after (1) the contents of an element.
static void generate(Node *node, int which) {
    findAllRules(node, which + 1);
    sheet.isGenerated = 1;
    Style *style = makeStyle(node->style);
    const char *text = readContent(style->content, node);
    if (!text || style->display == DisplayNone) return;
    Node *made = node->generated[which];
    if (!made) {
        made = node->generated[which] = takeFromPool(&sheet.document->pool, sizeof *made);
        made->name = "";
        made->parent = node;
        made->first = made->last = takeFromPool(&sheet.document->pool, sizeof *made);
        *made->first = (Node){ .kind = NodeText, .name = "", .parent = made };
    }
    made->style = made->first->style = style;
    made->first->text = text;
}

// What is in a drawing has the drawing's own lengths, which is zoomed as a whole when it is drawn.
static const Style *aroundInDrawing(const Node *node, const Style *around, Style *plain) {
    if (!node->isSvg || !node->parent || !node->parent->isSvg || around->zoom == 1) return around;
    *plain = *around;
    zoomInherited(plain, 1 / around->zoom);
    return plain;
}

static void styleElement(Node *node, const Style *around) {
    Style plain;
    const Style *shared = around;
    around = aroundInDrawing(node, around, &plain);
    const char *own = attributeOf(node, "style");
    foundGenerated = 0;
    sheet.subject = node;
    sheet.isGenerated = 0;
    findAllRules(node, 0);
    int count = foundCount;
    addHints(node);
    if (own) addFound(readDeclarations(own, own + strlen(own)), 0x8000000, 0);
    if (sheet.document->isOld && strcmp(node->name, "table") == 0) { // its text starts anew
        Style anew = *around;
        anew.font = (FontChoice){ 16 * around->zoom, 400, 0, around->font.family, 0 };
        anew.lineHeight = (Length){ 0, 0, 1 };
        anew.textAlign = AlignStart;
        anew.whiteSpace = SpaceNormal;
        node->style = makeStyle(&anew);
    } else node->style = foundCount == count && around == shared ? sharedStyle(around) : makeStyle(around);
    if (!node->parent) sheet.rootSize = node->style->font.size / node->style->zoom;
    for (int which = 0; which < 2; which++) {
        if (node->generated[which]) node->generated[which]->style = NULL;
        if (foundGenerated & 1 << which && node->style->display != DisplayNone) generate(node, which);
    }
}

// The frames of an animation, each with the style an element has in it.
int readFrames(Document *document, Node *node, const char *name, const Style *style, MotionFrame *frames, int limit, Pool *pool) {
    if (sheet.document != document) return 0;
    const Frames *all = sheet.frames;
    while (all && strcmp(all->name, name) != 0) all = all->next;
    Pool *before = sheet.pool;
    const Style *around = node->parent && node->parent->style ? node->parent->style : &plainStyle;
    int count = 0;
    sheet.pool = pool;
    sheet.subject = node;
    zoomNow = style->zoom;
    for (const Frame *frame = all ? all->first : NULL; frame && count < limit; frame = frame->next) {
        MotionFrame *one = &frames[count++];
        Style *own = take(sizeof *own);
        *own = *style;
        *one = (MotionFrame){ .place = frame->place, .style = own };
        for (const Declaration *declaration = frame->declarations; declaration; declaration = declaration->next) {
            if (declaration->property == PropertyCustom) continue;
            if (declaration->property == PropertyAnimationEase) { one->hasEase = readEase(declaration->value, &one->ease); continue; }
            unsigned groups = groupOf(declaration->property);
            if (!groups) continue;
            one->groups |= groups;
            applyFound(own, around, declaration);
        }
        if (one->groups & GroupTurn) joinMoves(own);
    }
    zoomNow = 1;
    sheet.pool = before;
    return count;
}

#define CHANGED_INHERITED 1
#define CHANGED_OWN 2

// Lists are made anew with every style. Where they say the same the old ones are kept, so that styles can be compared as they are.
static int isSameGradient(const Gradient *one, const Gradient *other) { return one == other || (one && other && memcmp(one, other, sizeof *one) == 0); }
static int isSameText(const char *one, const char *other) { return one == other || (one && other && strcmp(one, other) == 0); }

static void keepBackdrops(Backdrops *now, const Backdrops *old) {
    if (now->count != old->count) return;
    for (int index = 0; index < now->count; index++) {
        Backdrop *one = &now->list[index], *other = &old->list[index];
        if (!isSameGradient(one->gradient, other->gradient) || !isSameText(one->picture, other->picture) || one->base != other->base) return;
        Backdrop alike;
        memcpy(&alike, one, sizeof alike);
        alike.gradient = other->gradient; alike.picture = other->picture; alike.image = other->image;
        if (memcmp(&alike, other, sizeof alike) != 0) return;
    }
    now->list = old->list;
}
#define KEEP_LIST(kind, member) { const kind *one = style->member, *other = old->member; for (; one && other; one = one->next, other = other->next) { kind alike; memcpy(&alike, one, sizeof alike); alike.next = other->next; if (memcmp(&alike, other, sizeof alike) != 0) break; } if (!one && !other) style->member = old->member; }
#define KEEP_TEXT(member) if (isSameText(style->member, old->member)) style->member = old->member
static void keepAlike(Style *style, const Style *old) {
    keepBackdrops(&style->backdrop, &old->backdrop);
    keepBackdrops(&style->mask, &old->mask);
    KEEP_LIST(Shadow, shadows) KEEP_LIST(Shadow, textShadows) KEEP_LIST(Filter, filters[0]) KEEP_LIST(Filter, filters[1])
    KEEP_TEXT(turn); KEEP_TEXT(content); KEEP_TEXT(containerName); KEEP_TEXT(areas); KEEP_TEXT(area); KEEP_TEXT(cut); KEEP_TEXT(filter);
    #define KEEP_STEPS(member) if (style->member && old->member && style->member->count == old->member->count && memcmp(style->member->steps, old->member->steps, (size_t)style->member->count * sizeof style->member->steps[0]) == 0) style->member = old->member
    KEEP_STEPS(moves); KEEP_STEPS(ownMoves[0]); KEEP_STEPS(ownMoves[1]); KEEP_STEPS(ownMoves[2]); KEEP_STEPS(ownMoves[3]);
    if (style->clipShape && old->clipShape && style->clipShape->count == old->clipShape->count && memcmp(style->clipShape, old->clipShape, sizeof *style->clipShape + (style->clipShape->kind == ClipPolygon ? (size_t)style->clipShape->count * sizeof style->clipShape->points[0] : 0)) == 0) style->clipShape = old->clipShape;
    if (style->columns.count == old->columns.count && style->columns.count && memcmp(style->columns.tracks, old->columns.tracks, (size_t)style->columns.count * sizeof *style->columns.tracks) == 0) style->columns.tracks = old->columns.tracks;
    if (style->rows.count == old->rows.count && style->rows.count && memcmp(style->rows.tracks, old->rows.tracks, (size_t)style->rows.count * sizeof *style->rows.tracks) == 0) style->rows.tracks = old->rows.tracks;
    keepMotions(style, old);
}

static int hasEdges(const Style *style) { for (int side = 0; side < 4; side++) if (style->borders[side].isShown && style->borders[side].width > 0) return 1; return 0; }

// Whether another style only makes something look different, and everything stays where it is.
int isOnlyLooks(const Style *old, const Style *now) {
    Style one, other;
    memcpy(&one, old, sizeof one);
    memcpy(&other, now, sizeof other);
    int hadBox = old->background >> 24 || old->backdrop.count || old->shadows || old->outline.isShown || hasEdges(old), hasBox = now->background >> 24 || now->backdrop.count || now->shadows || now->outline.isShown || hasEdges(now);
    if (hadBox != hasBox && (!pagesHaveScripts || now->display == DisplayInline)) return 0;     // it has no box yet to be drawn
    if ((old->mask.count > 0) != (now->mask.count > 0) || (!old->turn != !now->turn && !pagesHaveScripts)) return 0;
    #define SAME(member) memcpy(&one.member, &other.member, sizeof one.member)
    SAME(color); SAME(fillColor); SAME(hasFillColor); SAME(decoration); SAME(ruling); SAME(hasOwnLines); SAME(background); SAME(backdrop); SAME(mask); SAME(shadows); SAME(textShadows); SAME(clipShape); SAME(filters); SAME(filter);
    SAME(outline); SAME(outlineOffset); SAME(radius); SAME(radiusDown); SAME(opacity); SAME(turn); SAME(moves); SAME(ownMoves); SAME(isTurned); SAME(shift); SAME(origin); SAME(eye); SAME(perspective); SAME(hasLevel); SAME(level); SAME(isIsolated); SAME(isPassed); SAME(isHidden);
    SAME(transitions); SAME(animations);
    if (old->customs != now->customs) SAME(customs);        // what they change is seen in the rest
    for (int side = 0; side < 4; side++) { SAME(borders[side].color); SAME(borders[side].hasColor); SAME(borders[side].line); }
    #undef SAME
    return memcmp(&one, &other, sizeof one) == 0;
}

static void noteLooks(Node *node, Style *old) {
    Document *document = sheet.document;
    if (!isOnlyLooks(old, node->style) || document->looksCount == LOOKS_LIMIT) { document->wantsLayout = 1; return; }
    document->looks[document->looksCount++] = (NodeLooks){ node, old };
}

static int haveSameCustoms(const Customs *one, const Customs *other) {
    if (one == other) return 1;
    if (!one || !other || one->outer != other->outer || one->mask != other->mask) return 0;
    return memcmp(one->slots, other->slots, (one->mask + 1) * sizeof *one->slots) == 0;
}

// Makes the style of an element once more. What is another about it; if nothing is, it has the old one still.
static unsigned styleAgain(Node *node) {
    Style *old = node->needsStyle ? NULL : node->style, *oldParts[2] = { NULL, NULL };
    const char *oldTexts[2] = { NULL, NULL };
    int isNew = node->needsStyle || !old;
    for (int which = 0; which < 2; which++) if (node->generated[which] && node->generated[which]->style) { oldParts[which] = node->generated[which]->style; oldTexts[which] = node->generated[which]->first->text; }
    sheet.base = NULL;
    styleElement(node, node->parent && node->parent->style ? node->parent->style : &plainStyle);
    for (int which = 0; which < 2; which++) {
        Node *part = node->generated[which];
        Style *now = part ? part->style : NULL;
        if (!now && !oldParts[which]) continue;
        if (!now || !oldParts[which] || !isSameText(part->first->text, oldTexts[which])) { sheet.document->wantsLayout = 1; continue; }
        part->first->text = oldTexts[which];
        keepAlike(now, oldParts[which]);
        if (haveSameCustoms(oldParts[which]->customs, now->customs)) now->customs = oldParts[which]->customs;
        if (memcmp(now, oldParts[which], sizeof *now) == 0) { part->style = part->first->style = oldParts[which]; continue; }
        beginTransitions(sheet.document, part, oldParts[which], now);
        noteLooks(part, oldParts[which]);
    }
    node->needsStyle = 0;
    if (isNew) { sheet.document->wantsLayout = 1; return CHANGED_INHERITED | CHANGED_OWN; }
    Style *style = node->style;
    if (haveSameCustoms(old->customs, style->customs)) style->customs = old->customs;
    if (old->ink && style->ink && memcmp(old->ink, style->ink, sizeof *style->ink) == 0) style->ink = old->ink;
    keepAlike(style, old);
    unsigned change = (memcmp(old, style, offsetof(Style, display)) != 0 ? CHANGED_INHERITED : 0) | (memcmp((char *)old + offsetof(Style, display), (char *)style + offsetof(Style, display), sizeof *style - offsetof(Style, display)) != 0 ? CHANGED_OWN : 0);
    if (!change) { node->style = old; return 0; }
    if (node->isSvg) sheet.document->wantsLayout = 1;       // drawings are made anew with it
    beginTransitions(sheet.document, node, old, style);
    noteLooks(node, old);
    return change;
}

static int hasMark(const Node *node, unsigned round) {
    if (nameOf(node->name)->mark == round || (node->identity && nameOf(node->identity)->mark == round)) return 1;
    for (int index = 0; index < node->classCount; index++) if (nameOf(node->classes[index])->mark == round) return 1;
    return 0;
}

static int isKeyless(const Node *node) {
    for (int index = 0; index < keyless.count; index++) if (matchesAlone(node, keyless.list[index])) return 1;
    return 0;
}

// Goes through `top` and what is in it. Styles are made again for those that have a name with the mark
// of this round (0: none), or all if `isAll`; for `top` if `isTop`; for new ones; and for those that get
// something from the element around them that is another now.
static void restyleWithin(Node *top, unsigned round, int isAll, int isTop) {
    for (Node *node = top; node; node = nodeAfter(node, top)) {
        unsigned around = node == top ? 0 : node->parent->styleChange;
        if (node->kind == NodeText) {
            if (node->needsStyle || !node->style) sheet.document->wantsLayout = 1;
            if (around || node->needsStyle || !node->style) { node->style = node->parent->style; node->needsStyle = 0; }
            continue;
        }
        int isWanted = isAll || (isTop && node == top) || node->needsStyle || !node->style || around & CHANGED_INHERITED || (around && node->style->takesOwn) || (round && (hasMark(node, round) || isKeyless(node)));
        findAround(node, node != top);
        node->styleChange = isWanted ? styleAgain(node) : 0;
    }
}

static unsigned newRound(void) { static unsigned round; keyless.count = 0; if (!++round) round = 1; return round; }

// Marks the names by which the rules are found that ask about `name`, for those of the elements that are at
// `kinds` from it. Whether there are any; *isAll: there is one without such a name.
static int markMentioned(const char *name, unsigned kinds, unsigned round, int *isAll) {
    int count = 0;
    for (const Mention *mention = *mentionsOf(name); mention; mention = mention->next) {
        if (mention->name != name || !(mention->kinds & kinds)) continue;
        count++;
        if (mention->key) nameOf(mention->key)->mark = round;
        else if (keyless.count < KEYLESS_LIMIT && name != sheet.namePlace && name != sheet.nameEmpty) keyless.list[keyless.count++] = mention->selector;   // but not for what depends on its place
        else *isAll = 1;
    }
    return count > 0;
}

static void restyleBeside(Node *node, unsigned round, int isAll) { for (Node *other = node->next; other; other = other->next) if (other->kind == NodeElement) restyleWithin(other, round, isAll, 0); }

static void restyleFor(const NodeChange *change) {
    Node *node = change->node;
    for (const Node *around = node->parent; around; around = around->parent) if (around->needsStyle) return;       // it is new with all that is in it, and gets its style with that
    int isAll = 0;
    unsigned round = newRound();
    if (change->kind == ChangeAny) { restyleWithin(node, 0, 1, 1); restyleBeside(node, 0, 1); return; }
    if (change->kind == ChangeOwn) { restyleWithin(node, 0, 0, 1); return; }
    if (change->kind == ChangeName) {
        int isOwn = markMentioned(change->name, REACHES_OWN, round, &isAll);
        round = newRound();
        isAll = 0;
        if (markMentioned(change->name, REACHES_BELOW, round, &isAll) || isOwn) restyleWithin(node, round, isAll, isOwn);
        round = newRound();
        isAll = 0;
        if (markMentioned(change->name, REACHES_BESIDE, round, &isAll)) restyleBeside(node, round, isAll);
        return;
    }
    // Of what is in it any may have another place now, which goes for all in them and beside them; and it may have become empty, or not be so any more.
    markMentioned(sheet.namePlace, REACHES_OWN | REACHES_BELOW | REACHES_BESIDE, round, &isAll);
    int isTop = markMentioned(sheet.nameEmpty, REACHES_OWN | REACHES_BELOW, round, &isAll);
    restyleWithin(node, round, isAll, isTop);
    round = newRound();
    isAll = 0;
    if (markMentioned(sheet.nameEmpty, REACHES_BESIDE, round, &isAll)) restyleBeside(node, round, isAll);
}

static int isInUse(const SheetSource *source) { return source->text && !source->isOff && (!source->media || mediaHolds(source->media, source->media + strlen(source->media))); }

static void readSource(SheetSource *source) {
    sheet.source = source;
    sheet.base = source->address;
    readSheet(source->text, source->text + strlen(source->text), 0);
    sheet.source = NULL;
    sheet.base = NULL;
    source->isRead = 1;
    sheet.document->readSheets++;
}

// A page and what is in its <iframe>s take turns, and reading sheets takes long: each keeps what was read of its own.
static void useSheets(Document *document) {
    Document *last = sheet.document;
    if (last == document) return;
    if (last && (last->sheetsAside = malloc(sizeof sheet))) *last->sheetsAside = sheet;
    if (document->sheetsAside) sheet = *document->sheetsAside; else memset(&sheet, 0, sizeof sheet);
    free(document->sheetsAside);
    document->sheetsAside = NULL;
}

unsigned sheetReadings;
static void readAllSheets(Document *document, double width, double height) {
    int position = 0;
    sheetReadings++;
    free(document->sheetsAside);
    document->sheetsAside = NULL;
    emptyPool(&document->sheetPool);
    memset(&sheet, 0, sizeof sheet);
    document->hasCheckRules = document->hasOtherSheets = document->readSheets = 0;
    sheet.document = document;
    sheet.width = width;
    sheet.height = height;
    sheet.rootSize = 16;
    sheet.pool = &document->sheetPool;
    sheet.nameEmpty = nameIn(document, ":empty", 6);
    sheet.namePlace = nameIn(document, ":place", 6);
    sheet.isUsual = 1;
    if (!document->isDrawing) readSheet(usualSheet, usualSheet + strlen(usualSheet), 0);
    static const char withScripts[] = "noscript{display:none}";
    if (pagesHaveScripts) readSheet(withScripts, withScripts + strlen(withScripts), 0);
    sheet.isUsual = 0;
    for (SheetSource *source = document->sheets; source; source = source->next) {
        source->position = ++position;
        source->isRead = 0;
        if (isInUse(source)) readSource(source);
    }
}

// Reads the sheets that have come to those there were, which only changes styles of elements their rules
// can be for. 0: one is gone or another, and all have to be read again.
static int readMoreSheets(Document *document) {
    int position = 0, count = 0;
    sheetReadings++;
    for (SheetSource *source = document->sheets; source; source = source->next) if (source->isRead) { if (!isInUse(source)) return 0; count++; }
    if (count != document->readSheets) return 0;
    sheet.pool = &document->sheetPool;
    sheet.round = newRound();
    sheet.hasAnyKey = 0;
    for (SheetSource *source = document->sheets; source; source = source->next) {
        source->position = ++position;
        if (!source->isRead && isInUse(source)) readSource(source);
    }
    unsigned round = sheet.round;
    sheet.round = 0;
    sheet.pool = &document->stylePool;
    document->hasOtherSheets = 0;
    if (document->readSheets > count) restyleWithin(document->root, round, sheet.hasAnyKey, 0);
    return 1;
}

static int areSheetsFor(const Document *document, double width, double height) { return sheet.document == document && sheet.width == width && sheet.height == height; }

unsigned stylesMade;
static void styleAll(Document *document) {
    stylesMade++;
    loseMotionStyles(document);
    document->looksCount = 0;
    emptyPool(&document->stylePool);
    document->laidRound++;          // another style can be in the same place
    memset(sheet.shared, 0, sizeof sheet.shared);
    sheet.pool = &document->stylePool;
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        sheet.base = NULL;
        if (node->kind == NodeElement) findAround(node, node->parent != NULL);
        if (node->kind == NodeElement) styleElement(node, node->parent ? node->parent->style : &plainStyle); else node->style = node->parent->style;
        node->needsStyle = 0;
    }
    document->stylePieces = document->stylePool.pieceCount;
    if (document->hasAnimations || document->moving) goOnWithMotions(document);
}

void styleDocument(Document *document, double width, double height) {
    useSheets(document);
    if (!areSheetsFor(document, width, height) || document->hasOtherSheets) readAllSheets(document, width, height);
    styleAll(document);
}

void restyleFrom(Document *document, Node *changed, double width, double height) {
    useSheets(document);
    if (!areSheetsFor(document, width, height) || !changed->parent || document->hasOtherSheets) { styleDocument(document, width, height); return; }
    restyleFor(&(NodeChange){ changed, NULL, ChangeAny });
}

// Those of another document are kept here meanwhile. That happens once at a time: what is in the
// file of a drawing does not lead to another one.
static struct Sheets keptSheets;

int borrowSheets(Document *document) {
    if (sheet.document == document || keptSheets.document) return 0;
    keptSheets = sheet;
    memset(&sheet, 0, sizeof sheet);
    if (document->sheetsAside) sheet = *document->sheetsAside;
    else readAllSheets(document, keptSheets.width > 0 ? keptSheets.width : 800, keptSheets.height > 0 ? keptSheets.height : 600);
    if (!keptSheets.document) keptSheets.document = document;      // there were none; it only must not be done twice
    return 1;
}

void returnSheets(void) {
    if (sheet.document->sheetsAside) *sheet.document->sheetsAside = sheet;
    if (keptSheets.document == sheet.document) memset(&keptSheets, 0, sizeof keptSheets);
    sheet = keptSheets;
    memset(&keptSheets, 0, sizeof keptSheets);
}

void styleDrawing(Document *document) {
    int isBorrowed = borrowSheets(document);
    styleAll(document);
    if (isBorrowed) returnSheets();
}

Style *styleUnder(Node *node, const Style *around, Pool *pool) {
    const char *own = attributeOf(node, "style");
    Pool *before = sheet.pool;
    sheet.pool = pool;
    findAround(node, 0);
    findAllRules(node, 0);
    addHints(node);
    if (own) addFound(readDeclarations(own, own + strlen(own)), 0x8000000, 0);
    Style plain, *style = makeStyle(aroundInDrawing(node, around, &plain));
    sheet.pool = before;
    return style;
}

// 0: nothing is another now, 1: only looks (document->looks), 2: it has to be laid out.
int updateLooks(Document *document, double width, double height) {
    useSheets(document);
    int isAny = document->wantsStyles || document->hasOtherSheets || document->hasMovedSheets || document->hasMovedControls;
    if (isAny) holdMotions(document);       // styles are compared as they are to be, not as they are seen on their way there
    if (document->hasMovedSheets) renewSheets(document);
    if (document->hasMovedControls) { renewControls(document); document->wantsLayout = 1; }
    double rootSize = sheet.rootSize;
    int isAll = !areSheetsFor(document, width, height) || document->wantsStyles == ChangedAll || !document->root->style || document->stylePool.pieceCount > document->stylePieces * 3 + 64;
    if (!isAll && document->hasOtherSheets) isAll = !readMoreSheets(document);
    sheet.pool = &document->stylePool;
    for (int index = 0; index < document->changedCount; index++) {
        const NodeChange *change = &document->changed[index];
        change->node->hasOthers = 0;
        if (!isAll && isInDocument(document, change->node)) restyleFor(change);
    }
    if (isAll || sheet.rootSize != rootSize) { styleDocument(document, width, height); document->wantsLayout = 1; }
    if (isAny) goOnWithMotions(document);
    int isOther = document->wantsLayout ? 2 : document->looksCount > 0;
    if (isOther == 2) document->looksCount = 0;
    document->changedCount = document->wantsLayout = 0;
    document->wantsStyles = ChangedNothing;
    return isOther;
}

int updateStyles(Document *document, double width, double height) { int isOther = updateLooks(document, width, height); document->looksCount = 0; return isOther > 0; }

void forgetStyles(Document *document) {
    if (sheet.document == document) memset(&sheet, 0, sizeof sheet);
    free(document->sheetsAside);
    document->sheetsAside = NULL;
}

// MARK: - Looking for elements

struct Query { Pool pool; SelectorList *list; };

Query *readQuery(Document *document, const char *text) {
    Query *query = calloc(1, sizeof *query);
    Pool *before = sheet.pool;
    Document *styled = sheet.document;
    if (!query) return NULL;
    const char *end = text + strlen(text);
    int parts = 1, count = 0, wasQuery = sheet.isQuery;
    sheet.document = document;      // whose names they are
    sheet.pool = &query->pool;
    sheet.isQuery = 1;              // it says nothing about the document's sheets
    query->list = readSelectors(text, end);
    for (const char *from = text; (from = findOutside(from, end, ",")) < end; from++) parts++;
    for (SelectorList *one = query->list; one; one = one->next) count++;
    sheet.document = styled;
    sheet.pool = before;
    sheet.isQuery = wasQuery;
    static const char *const never[] = { ":target", ":valid", ":invalid", ":visited", ":indeterminate", ":placeholder-shown", ":autofill", ":-webkit-", ":-moz-", ":has(", "::", ":lang(", ":modal", ":fullscreen", ":default", ":optional", ":popover-open", ":defined" };
    for (size_t index = 0; count < parts && index < sizeof never / sizeof never[0]; index++) if (strstr(text, never[index])) return query;  // as if nothing were so
    if (count < parts) { freeQuery(query); return NULL; }
    return query;
}

int answersQuery(const Node *node, const Query *query, const Node *scope) {
    int answers = 0;
    if (node->kind != NodeElement || node->name[0] == '#') return 0;
    sheet.scope = scope;
    for (const SelectorList *one = query->list; one && !answers; one = one->next) answers = matches(node, one->selector);
    sheet.scope = NULL;         // in a sheet it is the root
    return answers;
}

void freeQuery(Query *query) { if (query) emptyPool(&query->pool); free(query); }

// What scripts can ask about a style. The width and height are for the layout to say.
static double describedZoom = 1;
static void addLength(Buffer *text, Length length) {
    char written[64] = "auto";
    if (!length.isAuto) snprintf(written, sizeof written, length.percent != 0 ? "%g%%" : "%gpx", length.percent != 0 ? length.percent : length.pixels / describedZoom);
    addToBuffer(text, written, strlen(written));
}
static void addColor(Buffer *text, uint32_t color) {
    char written[64];
    unsigned alpha = color >> 24;
    if (alpha == 255) snprintf(written, sizeof written, "rgb(%u, %u, %u)", color >> 16 & 255, color >> 8 & 255, color & 255);
    else snprintf(written, sizeof written, "rgba(%u, %u, %u, %g)", color >> 16 & 255, color >> 8 & 255, color & 255, (double)(int)(alpha / 255.0 * 1000 + 0.5) / 1000);
    addToBuffer(text, written, strlen(written));
}

int describeStyle(const Node *node, const char *property, Buffer *text) {
    static const char *const displays[] = { "inline", "block", "inline-block", "list-item", "contents", "none", "table-row-group", "table-row", "table-cell", "table-caption", "table-column" };
    static const char *const positions[] = { "static", "relative", "absolute", "fixed", "sticky" }, *const sides[] = { "top", "right", "bottom", "left" };
    static const char *const aligns[] = { "left", "center", "right", "start" }, *const spaces[] = { "normal", "nowrap", "pre", "pre-wrap", "pre-line" };
    const Style *style = node->style;
    const char *word = NULL;
    char written[64];
    describedZoom = style->zoom;
    if (property[0] == '-' && property[1] == '-') {
        Buffer filled = { 0 };
        const char *known = customValue(style->customs, nameIn(sheet.document, property, strlen(property)));
        if (known && fillVariables(known, style->customs, &filled, 0) && filled.length) { const char *from = filled.bytes; while (isBlank(*from)) from++; addToBuffer(text, from, strlen(from)); }
        freeBuffer(&filled);
        return 1;
    }
    if (strcmp(property, "display") == 0) word = style->display == DisplayBlock && style->inside == InsideFlex ? "flex" : style->display == DisplayBlock && style->inside == InsideGrid ? "grid" : style->display == DisplayBlock && style->inside == InsideTable ? "table" : displays[style->display];
    else if (strcmp(property, "position") == 0) word = positions[style->position];
    else if (strcmp(property, "isolation") == 0) word = style->isIsolated ? "isolate" : "auto";
    else if (strcmp(property, "pointer-events") == 0) word = style->isPassed ? "none" : "auto";
    else if (strcmp(property, "visibility") == 0) word = style->isHidden ? "hidden" : "visible";
    else if (strcmp(property, "float") == 0) word = style->floating == FloatLeft ? "left" : style->floating == FloatRight ? "right" : "none";
    else if (strcmp(property, "text-align") == 0) word = aligns[style->textAlign];
    else if (strcmp(property, "white-space") == 0) word = spaces[style->whiteSpace];
    else if (isAmong(property, "overflow overflow-x overflow-y")) word = style->overflow & OVERFLOW_SCROLLED ? "auto" : style->overflow ? "hidden" : "visible";
    else if (strcmp(property, "box-sizing") == 0) word = style->isBorderBox ? "border-box" : "content-box";
    else if (strcmp(property, "font-weight") == 0) { snprintf(written, sizeof written, "%d", style->font.weight); word = written; }
    else if (strcmp(property, "font-style") == 0) word = style->font.isItalic ? "italic" : "normal";
    else if (strcmp(property, "font-family") == 0) word = familyNamed(style->font.family);
    else if (strcmp(property, "flex-direction") == 0) word = style->isColumn ? style->isReversed ? "column-reverse" : "column" : style->isReversed ? "row-reverse" : "row";
    else if (strcmp(property, "direction") == 0) word = style->isRightToLeft ? "rtl" : "ltr";
    else if (isAmong(property, "transform animation-name transition-property")) word = "none";
    else if (isAmong(property, "transition-duration transition-delay animation-duration animation-delay")) word = "0s";
    else if (strcmp(property, "color") == 0) { addColor(text, style->color); return 1; }
    else if (strcmp(property, "background-color") == 0) { addColor(text, style->background); return 1; }
    else if (strcmp(property, "font-size") == 0) { addLength(text, (Length){ style->font.size, 0, 0 }); return 1; }
    else if (strcmp(property, "line-height") == 0) { if (style->lineHeight.isAuto) word = "normal"; else { addLength(text, (Length){ style->lineHeight.pixels + style->lineHeight.percent * style->font.size / 100, 0, 0 }); return 1; } }
    else if (strcmp(property, "opacity") == 0) { snprintf(written, sizeof written, "%g", style->opacity); word = written; }
    else if (strcmp(property, "z-index") == 0) { snprintf(written, sizeof written, "%d", style->level); word = style->hasLevel ? written : "auto"; }
    else if (strcmp(property, "order") == 0) { snprintf(written, sizeof written, "%d", style->order); word = written; }
    else if (strcmp(property, "min-width") == 0) { addLength(text, style->leastWidth.isAuto ? (Length){ 0, 0, 0 } : style->leastWidth); return 1; }
    else if (strcmp(property, "min-height") == 0) { addLength(text, style->leastHeight.isAuto ? (Length){ 0, 0, 0 } : style->leastHeight); return 1; }
    else if (strcmp(property, "max-width") == 0) { if (style->mostWidth.isAuto) word = "none"; else { addLength(text, style->mostWidth); return 1; } }
    else if (strcmp(property, "max-height") == 0) { if (style->mostHeight.isAuto) word = "none"; else { addLength(text, style->mostHeight); return 1; } }
    for (int side = 0; side < 4 && !word; side++) {
        if (strcmp(property, sides[side]) == 0) { addLength(text, style->offsets[side]); return 1; }
        size_t length = strlen(sides[side]);
        if (strncmp(property, "margin-", 7) == 0 && strcmp(property + 7, sides[side]) == 0) { addLength(text, style->margin[side].isAuto ? (Length){ 0, 0, 0 } : style->margin[side]); return 1; }
        if (strncmp(property, "padding-", 8) == 0 && strcmp(property + 8, sides[side]) == 0) { addLength(text, style->padding[side]); return 1; }
        if (strncmp(property, "border-", 7) == 0 && strncmp(property + 7, sides[side], length) == 0) {
            const Edge *edge = &style->borders[side];
            if (strcmp(property + 7 + length, "-width") == 0) { addLength(text, (Length){ edge->isShown ? edge->width : 0, 0, 0 }); return 1; }
            if (strcmp(property + 7 + length, "-color") == 0) { addColor(text, edge->hasColor ? edge->color : style->color); return 1; }
            if (strcmp(property + 7 + length, "-style") == 0) word = edge->isShown ? "solid" : "none";
        }
    }
    if (word) addToBuffer(text, word, strlen(word));
    return word != NULL;
}

int knowsProperty(const char *property) {
    if (property[0] == '-' && property[1] == '-') return 1;
    for (size_t index = 0; index < PropertyCount; index++) if (strcmp(property, properties[index].name) == 0) return 1;
    return 0;
}
