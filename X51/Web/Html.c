// HTML: from the bytes of a page to its tree of elements. Pages with mistakes in them get a
// tree too; the most usual ones, tags that were never closed, one that is as it was meant.
#include <ctype.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

int pagesHaveScripts;

#define DEEPEST 400         // elements in elements; what is deeper stays beside its parent

// MARK: - Names

const char *nameIn(Document *document, const char *text, size_t length) {
    uint32_t hash = 2166136261u;
    for (size_t index = 0; index < length; index++) hash = (hash ^ (unsigned char)text[index]) * 16777619u;
    Name **bucket = &document->names[(hash ^ hash >> 16) % NAME_BUCKETS];
    for (Name *name = *bucket; name; name = name->next) if (name->length == length && memcmp(name->text, text, length) == 0) return name->text;
    Name *name = takeFromPool(&document->pool, sizeof *name + length + 1);
    memcpy(name->text, text, length);
    name->length = length;
    name->next = *bucket;
    *bucket = name;
    return name->text;
}

static const char *smallNameIn(Document *document, const char *text, size_t length) {
    char small[64];
    if (length > sizeof small) length = sizeof small;
    for (size_t index = 0; index < length; index++) small[index] = (char)tolower((unsigned char)text[index]);
    return nameIn(document, small, length);
}

const char *attributeOf(const Node *node, const char *name) {
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) if (strcmp(attribute->name, name) == 0) return attribute->value;
    return NULL;
}

// MARK: - Characters with a name

static const struct { const char *name; unsigned character; } entities[] = {
    { "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' }, { "apos", '\'' }, { "nbsp", 0xA0 }, { "iexcl", 0xA1 }, { "cent", 0xA2 }, { "pound", 0xA3 },
    { "curren", 0xA4 }, { "yen", 0xA5 }, { "brvbar", 0xA6 }, { "sect", 0xA7 }, { "uml", 0xA8 }, { "copy", 0xA9 }, { "ordf", 0xAA }, { "laquo", 0xAB }, { "not", 0xAC },
    { "shy", 0xAD }, { "reg", 0xAE }, { "macr", 0xAF }, { "deg", 0xB0 }, { "plusmn", 0xB1 }, { "sup2", 0xB2 }, { "sup3", 0xB3 }, { "acute", 0xB4 }, { "micro", 0xB5 },
    { "para", 0xB6 }, { "middot", 0xB7 }, { "cedil", 0xB8 }, { "sup1", 0xB9 }, { "ordm", 0xBA }, { "raquo", 0xBB }, { "frac14", 0xBC }, { "frac12", 0xBD }, { "frac34", 0xBE },
    { "iquest", 0xBF }, { "times", 0xD7 }, { "szlig", 0xDF }, { "divide", 0xF7 }, { "AElig", 0xC6 }, { "aelig", 0xE6 }, { "ETH", 0xD0 }, { "eth", 0xF0 }, { "THORN", 0xDE },
    { "thorn", 0xFE }, { "Oslash", 0xD8 }, { "oslash", 0xF8 }, { "OElig", 0x152 }, { "oelig", 0x153 }, { "Scaron", 0x160 }, { "scaron", 0x161 }, { "fnof", 0x192 }, { "circ", 0x2C6 }, { "tilde", 0x2DC },
    { "ensp", 0x2002 }, { "emsp", 0x2003 }, { "thinsp", 0x2009 }, { "zwnj", 0x200C }, { "zwj", 0x200D }, { "ndash", 0x2013 }, { "mdash", 0x2014 }, { "lsquo", 0x2018 }, { "rsquo", 0x2019 },
    { "sbquo", 0x201A }, { "ldquo", 0x201C }, { "rdquo", 0x201D }, { "bdquo", 0x201E }, { "dagger", 0x2020 }, { "Dagger", 0x2021 }, { "bull", 0x2022 }, { "hellip", 0x2026 }, { "permil", 0x2030 },
    { "prime", 0x2032 }, { "Prime", 0x2033 }, { "lsaquo", 0x2039 }, { "rsaquo", 0x203A }, { "euro", 0x20AC }, { "trade", 0x2122 }, { "larr", 0x2190 }, { "uarr", 0x2191 }, { "rarr", 0x2192 },
    { "darr", 0x2193 }, { "harr", 0x2194 }, { "minus", 0x2212 }, { "lowast", 0x2217 }, { "radic", 0x221A }, { "infin", 0x221E }, { "asymp", 0x2248 }, { "ne", 0x2260 }, { "le", 0x2264 }, { "ge", 0x2265 },
    { "sdot", 0x22C5 }, { "check", 0x2713 }, { "hearts", 0x2665 }, { "lbrace", '{' }, { "rbrace", '}' }, { "lbrack", '[' }, { "rbrack", ']' }, { "num", '#' }, { "colon", ':' }, { "comma", ',' },
    { "period", '.' }, { "lpar", '(' }, { "rpar", ')' }, { "sol", '/' }, { "excl", '!' }, { "quest", '?' }, { "equals", '=' }, { "plus", '+' }, { "dollar", '$' }, { "percnt", '%' }, { "ast", '*' },
    { "commat", '@' }, { "lowbar", '_' }, { "grave", '`' }, { "vert", '|' }, { "bsol", '\\' }, { "NewLine", '\n' }, { "Tab", '\t' }
};

// Letters with a mark on them: &eacute; is e and acute.
static const struct { const char *mark, *letters; unsigned characters[14]; } marked[] = {
    { "grave", "AEIOUaeiou", { 0xC0, 0xC8, 0xCC, 0xD2, 0xD9, 0xE0, 0xE8, 0xEC, 0xF2, 0xF9 } },
    { "acute", "AEIOUYaeiouy", { 0xC1, 0xC9, 0xCD, 0xD3, 0xDA, 0xDD, 0xE1, 0xE9, 0xED, 0xF3, 0xFA, 0xFD } },
    { "circ", "AEIOUaeiou", { 0xC2, 0xCA, 0xCE, 0xD4, 0xDB, 0xE2, 0xEA, 0xEE, 0xF4, 0xFB } },
    { "tilde", "ANOano", { 0xC3, 0xD1, 0xD5, 0xE3, 0xF1, 0xF5 } },
    { "uml", "AEIOUaeiouyY", { 0xC4, 0xCB, 0xCF, 0xD6, 0xDC, 0xE4, 0xEB, 0xEF, 0xF6, 0xFC, 0xFF, 0x178 } },
    { "ring", "Aa", { 0xC5, 0xE5 } },
    { "cedil", "Cc", { 0xC7, 0xE7 } }
};

// Bytes 0x80 to 0x9F of the old Windows character set, which pages mean when they say Latin 1.
static const uint16_t windowsCharacters[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x192, 0x201E, 0x2026, 0x2020, 0x2021, 0x2C6, 0x2030, 0x160, 0x2039, 0x152, 0xFFFD, 0x17D, 0xFFFD,
    0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014, 0x2DC, 0x2122, 0x161, 0x203A, 0x153, 0xFFFD, 0x17E, 0x178
};

static unsigned characterNamed(const char *name, size_t length) {
    for (size_t index = 0; index < sizeof entities / sizeof entities[0]; index++)
        if (strlen(entities[index].name) == length && memcmp(entities[index].name, name, length) == 0) return entities[index].character;
    for (size_t index = 0; length > 1 && index < sizeof marked / sizeof marked[0]; index++) {
        const char *letter = strchr(marked[index].letters, name[0]);
        if (letter && strlen(marked[index].mark) == length - 1 && memcmp(marked[index].mark, name + 1, length - 1) == 0) return marked[index].characters[letter - marked[index].letters];
    }
    return 0;
}

// What follows an ampersand at `place`; where it ends, or `place` if it is only an ampersand.
static const char *readEntity(const char *place, const char *end, int isAttribute, Buffer *into) {
    const char *from = place + 1, *to = from;
    unsigned character = 0;
    if (from < end && *from == '#') {
        int base = 10;
        if (++from < end && (*from | 32) == 'x') { base = 16; from++; }
        for (to = from; to < end && isxdigit((unsigned char)*to) && (base == 16 || isdigit((unsigned char)*to)); to++) {
            if (character < 0x110000) character = character * (unsigned)base + (unsigned)(isdigit((unsigned char)*to) ? *to - '0' : (*to | 32) - 'a' + 10);
        }
        if (to == from) return place;
        if (character >= 0x80 && character < 0xA0) character = windowsCharacters[character - 0x80];
        if (!character || character > 0x10FFFF || (character >= 0xD800 && character < 0xE000)) character = 0xFFFD;
    } else {
        while (to < end && to - from < 12 && isalnum((unsigned char)*to)) to++;
        character = characterNamed(from, (size_t)(to - from));
        if (!character || ((to == end || *to != ';') && (isAttribute || character > 0xFF))) return place;
    }
    addCharacter(into, character);
    return to < end && *to == ';' ? to + 1 : to;
}

// Text as it is meant, in the document's memory.
static const char *readText(Document *document, const char *from, const char *end, int isAttribute) {
    Buffer text = { 0 };
    addToBuffer(&text, "", 0);
    while (from < end) {
        const char *plain = from;
        while (plain < end && *plain != '&' && *plain != '\r') plain++;
        addToBuffer(&text, from, (size_t)(plain - from));
        from = plain;
        if (from == end) break;
        const char *after = *from == '&' ? readEntity(from, end, isAttribute, &text) : from;
        if (after > from) { from = after; continue; }
        if (*from == '&') addToBuffer(&text, "&", 1);
        else if (from + 1 == end || from[1] != '\n') addToBuffer(&text, "\n", 1);
        from++;
    }
    const char *copy = copyToPool(&document->pool, text.bytes, text.length);
    freeBuffer(&text);
    return copy;
}

// MARK: - The tree

static Node *addNode(Document *document, Node *parent, enum NodeKind kind) {
    Node *node = takeFromPool(&document->pool, sizeof *node);
    node->kind = kind;
    node->name = "";
    node->text = kind == NodeText ? "" : NULL;
    node->parent = parent;
    if (parent) {
        node->previous = parent->last;
        if (parent->last) parent->last->next = node; else parent->first = node;
        parent->last = node;
    }
    return node;
}

static Node *addElement(Document *document, Node *parent, const char *name) {
    Node *node = addNode(document, parent, NodeElement);
    node->name = nameIn(document, name, strlen(name));
    return node;
}

static void addText(Document *document, Node *parent, const char *text) {
    if (*text) addNode(document, parent, NodeText)->text = text;
}

Node *nodeAfter(const Node *node, const Node *root) {
    if (node->first) return node->first;
    while (node != root && !node->next) node = node->parent;
    return node == root ? NULL : node->next;
}

Node *nodeWithIdentity(Document *document, const char *identity) {
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) if (node->identity && strcmp(node->identity, identity) == 0) return node;
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        const char *name = strcmp(node->name, "a") == 0 ? attributeOf(node, "name") : NULL;
        if (name && strcmp(name, identity) == 0) return node;
    }
    return NULL;
}

Node *linkAround(Node *node) {
    while (node && !(strcmp(node->name, "a") == 0 && attributeOf(node, "href"))) node = node->parent;
    return node;
}

struct PageReader;
static void noteFound(PageReader *reader, Node *node);
static void noteSeen(PageReader *reader, const Node *around);
typedef struct { Document *document; Node *current, *form; int depth, isPart; PageReader *reader; } Builder;     // form: the open one, wherever its tags are; isPart: a script has it read for somewhere in a page; reader: that has it read as it comes, or NULL

static void climbTo(Builder *builder, Node *node) { while (builder->current != node) { builder->current = builder->current->parent; builder->depth--; } }

// Ends the nearest element of those in `closed` unless one of `limits` is around the place before.
static int closeNearest(Builder *builder, const char *closed, const char *limits) {
    for (Node *node = builder->current; node->parent && node != builder->document->body && node != builder->document->head; node = node->parent) {
        if (isAmong(node->name, closed)) { climbTo(builder, node->parent); return 1; }
        if (isAmong(node->name, limits)) return 0;
    }
    return 0;
}

#define BLOCK_TAGS "address article aside blockquote center details dialog dir div dl fieldset figcaption figure footer form h1 h2 h3 h4 h5 h6 header hgroup hr main menu nav ol p pre search section summary table ul li dd dt"

// A new element ends those that cannot go on around it.
static void makeRoom(Builder *builder, const char *name) {
    static const struct { const char *names, *closed, *limits; } rules[] = {
        { BLOCK_TAGS, "p", "table td th caption button object" },
        { "li", "li", "ul ol menu dir table td th" }, { "dt dd", "dt dd", "dl table td th" },
        { "option optgroup", "option", "select datalist" }, { "optgroup", "optgroup", "select" },
        { "h1 h2 h3 h4 h5 h6", "h1 h2 h3 h4 h5 h6", BLOCK_TAGS " td th" },
        { "td th", "td th", "table" }, { "tr", "tr caption colgroup", "table" }, { "thead tbody tfoot", "thead tbody tfoot tr caption colgroup", "table" },
        { "input textarea select button", "select", "table" }, { "button", "button", "table form" }, { "a", "a", "td th table" }, { "rt rp", "rt rp", "ruby" }
    };
    for (size_t index = 0; index < sizeof rules / sizeof rules[0]; index++)
        if (isAmong(name, rules[index].names)) while (closeNearest(builder, rules[index].closed, rules[index].limits)) {}
}

// Some are kept in another form too.
static void takeAttribute(Document *document, Node *node, const char *name, const char *value) {
    if (strcmp(name, "id") == 0) node->identity = *value ? nameIn(document, value, strlen(value)) : NULL;
    if (strcmp(name, "class") != 0) return;
    int most = 0;
    for (const char *from = value; *from; from++) most += !isBlank(*from) && (from == value || isBlank(from[-1]));
    if (most > node->classRoom) { node->classes = takeFromPool(&document->pool, (size_t)most * sizeof *node->classes); node->classRoom = most; }
    node->classCount = 0;
    for (const char *from = value; *from;) {
        const char *to = from;
        while (*to && !isBlank(*to)) to++;
        if (to > from) node->classes[node->classCount++] = nameIn(document, from, (size_t)(to - from));
        from = *to ? to + 1 : to;
    }
}

static void addAttribute(Document *document, Node *node, const char *name, const char *value) {
    Attribute *attribute = takeFromPool(&document->pool, sizeof *attribute);
    attribute->name = name;
    attribute->value = value;
    attribute->next = node->attributes;
    node->attributes = attribute;
    takeAttribute(document, node, name, value);
}

void setAttribute(Document *document, Node *node, const char *name, const char *value) {
    Attribute **place = &node->attributes;
    node->laidStyle = NULL;
    while (*place && strcmp((*place)->name, name) != 0) place = &(*place)->next;
    if (!value) { if (*place) *place = (*place)->next; return; }
    const char *copy = copyToPool(&document->pool, value, strlen(value));
    if (!*place) { addAttribute(document, node, nameIn(document, name, strlen(name)), copy); return; }
    (*place)->value = copy;
    takeAttribute(document, node, (*place)->name, copy);
}

// Reads the attributes of a tag; where the tag ends.
// Names in drawings that have capitals. HTML does not mind how they are written, scripts do.
static const char drawnTags[] = "linearGradient radialGradient clipPath foreignObject textPath animateTransform animateMotion feGaussianBlur feColorMatrix feOffset feBlend feFlood feComposite feMerge feMergeNode feDropShadow feImage feTile feTurbulence feMorphology feComponentTransfer feFuncR feFuncG feFuncB feFuncA feDisplacementMap feDiffuseLighting feSpecularLighting fePointLight feDistantLight feSpotLight feConvolveMatrix";
static const char drawnAttributes[] = "viewBox preserveAspectRatio gradientUnits gradientTransform spreadMethod clipPathUnits maskUnits maskContentUnits patternUnits patternContentUnits patternTransform filterUnits primitiveUnits textLength lengthAdjust startOffset pathLength refX refY markerWidth markerHeight markerUnits stdDeviation baseFrequency numOctaves tableValues attributeName attributeType repeatCount repeatDur calcMode keyTimes keySplines keyPoints xChannelSelector yChannelSelector edgeMode kernelMatrix surfaceScale specularExponent specularConstant diffuseConstant limitingConeAngle pointsAtX pointsAtY pointsAtZ stitchTiles targetX targetY systemLanguage";

static const char *drawnName(Document *document, const char *name, const char *names) {
    size_t length = strlen(name);
    for (const char *from = names; *from;) {
        size_t own = strcspn(from, " "), same = 0;
        if (own == length) while (same < own && tolower((unsigned char)from[same]) == name[same]) same++;
        if (same == length) return nameIn(document, from, length);
        from += own + (from[own] == ' ');
    }
    return name;
}

static const char *readAttributes(Document *document, Node *node, const char *from, const char *end, int *endsItself) {
    *endsItself = 0;
    for (;;) {
        while (from < end && (isBlank(*from) || *from == '/')) { *endsItself = *from == '/'; from++; }
        if (from == end) return end;
        if (*from == '>') return from + 1;
        const char *name = from++;
        while (from < end && !isBlank(*from) && *from != '=' && *from != '>' && *from != '/') from++;
        size_t length = (size_t)(from - name);
        while (from < end && isBlank(*from)) from++;
        const char *value = "";
        if (from < end && *from == '=') {
            from++;
            while (from < end && isBlank(*from)) from++;
            const char *start = from;
            if (from < end && (*from == '"' || *from == '\'')) {
                const char *quote = memchr(from + 1, *from, (size_t)(end - from - 1));
                if (!quote) quote = end;
                value = readText(document, start + 1, quote, 1);
                from = quote < end ? quote + 1 : end;
            } else {
                while (from < end && !isBlank(*from) && *from != '>') from++;
                value = readText(document, start, from, 1);
            }
        }
        *endsItself = 0;
        if (node) {
            const char *known = smallNameIn(document, name, length);
            if (node->isSvg) known = drawnName(document, known, drawnAttributes);
            if (!attributeOf(node, known)) addAttribute(document, node, known, value);
        }
    }
}

static const char *findEndTag(const char *from, const char *end, const char *name) {
    size_t length = strlen(name);
    for (; (from = memchr(from, '<', (size_t)(end - from))); from++) {
        if ((size_t)(end - from) < length + 2) break;
        size_t index = 0;
        while (from[1] == '/' && index < length && tolower((unsigned char)from[2 + index]) == name[index]) index++;
        if (index == length && (from + 2 + length == end || !isalnum((unsigned char)from[2 + length]))) return from;
    }
    return end;
}

// What is written instead of a picture, and on a button that is one tag.
static void fillElement(Document *document, Node *node) {
    if (strcmp(node->name, "input") == 0) {
        const char *type = attributeOf(node, "type"), *value = attributeOf(node, "value"), *instead = attributeOf(node, "alt");
        if (type && isSameWord(type, "submit")) addText(document, node, value ? value : "Submit");
        if (type && isSameWord(type, "reset")) addText(document, node, value ? value : "Reset");
        if (type && isSameWord(type, "button")) addText(document, node, value && *value ? value : "\xC2\xA0");
        if (type && isSameWord(type, "image")) addText(document, node, instead ? instead : "Submit");
    }
    if (strcmp(node->name, "img") == 0) {
        const char *instead = attributeOf(node, "alt");
        if (instead) addText(document, node, instead);
    }
}

// <meta http-equiv=refresh content="5; url=next.html">
static void takeRefresh(Document *document, const Node *node) {
    const char *kind = attributeOf(node, "http-equiv"), *content = attributeOf(node, "content");
    if (!kind || !content || !isSameWord(kind, "refresh") || document->nextAddress) return;
    char *end;
    double delay = strtod(content, &end);
    while (isBlank(*end) || *end == ';' || *end == ',') end++;
    if (tolower((unsigned char)end[0]) != 'u' || tolower((unsigned char)end[1]) != 'r' || tolower((unsigned char)end[2]) != 'l') return;    // the same page again and again
    for (end += 3; isBlank(*end) || *end == '='; end++) {}
    size_t length = strlen(end);
    if (*end == '"' || *end == '\'') { const char *quote = strchr(end + 1, *end); end++; length = quote ? (size_t)(quote - end) : length - 1; }
    document->nextAddress = copyToPool(&document->pool, end, length);
    document->nextDelay = delay > 0 ? delay : 0;
}

// The sheet that is in an element or that it leads to; NULL: none.
static SheetSource *sheetOf(Document *document, Node *node) {
    const char *relation = attributeOf(node, "rel"), *text = NULL;
    int isLink = strcmp(node->name, "link") == 0 && relation && attributeOf(node, "href") && !attributeOf(node, "disabled");
    if (isLink) { // of the kinds it says, stylesheet but not an alternate one
        char small[64];
        size_t length = 0;
        for (; relation[length] && length + 1 < sizeof small; length++) small[length] = (char)tolower((unsigned char)relation[length]);
        small[length] = 0;
        isLink = isAmong("stylesheet", small) && !isAmong("alternate", small);
    }
    if (strcmp(node->name, "style") == 0) text = node->first && !node->first->next ? node->first->text : "";
    if (!isLink && !text) return NULL;
    SheetSource *sheet = takeFromPool(&document->pool, sizeof *sheet);
    sheet->text = text;
    sheet->link = node;
    sheet->media = attributeOf(node, "media");
    return sheet;
}

static void takeHeadElement(Document *document, Node *node) {
    if (strcmp(node->name, "meta") == 0) takeRefresh(document, node);
    if (strcmp(node->name, "title") == 0 && !*document->title && node->first && (node->parent == document->head || node->parent == document->body)) document->title = node->first->text;
    if (strcmp(node->name, "base") == 0 && !document->base) document->base = attributeOf(node, "href");
    SheetSource *sheet = sheetOf(document, node), **place = &document->sheets;
    if (!sheet) return;
    while (*place) place = &(*place)->next;
    *place = sheet;
}

// Rows are in a part of the table and cells in a row, also where nobody has said so.
static void addTableParts(Builder *builder, const char *tag) {
    int isCell = isAmong(tag, "td th");
    if (!isCell && strcmp(tag, "tr") != 0) return;
    if (strcmp(builder->current->name, "table") == 0 && builder->depth < DEEPEST) { builder->current = addElement(builder->document, builder->current, "tbody"); builder->depth++; }
    if (isCell && isAmong(builder->current->name, "tbody thead tfoot") && builder->depth < DEEPEST) { builder->current = addElement(builder->document, builder->current, "tr"); builder->depth++; }
}

static int isInDrawing(const Node *current) { return current->isSvg && strcmp(current->name, "foreignObject") != 0; }

static const char *openTag(Builder *builder, const char *from, const char *end) {
    Document *document = builder->document;
    const char *name = from;
    int endsItself;
    while (from < end && !isBlank(*from) && *from != '>' && *from != '/') from++;
    const char *tag = smallNameIn(document, name, (size_t)(from - name));
    if (isAmong(tag, "html head body")) {
        if (builder->isPart) return readAttributes(document, NULL, from, end, &endsItself);
        if (strcmp(tag, "body") == 0 && builder->current == document->head) builder->current = document->body;
        if (document->root->style) document->wantsStyles = ChangedAll;      // it is in sight already
        return readAttributes(document, strcmp(tag, "html") == 0 ? document->root : strcmp(tag, "head") == 0 ? document->head : document->body, from, end, &endsItself);
    }
    if (builder->current == document->head && !isAmong(tag, "title style link meta base script noscript template")) builder->current = document->body;
    // Some elements are never in a drawing: there its end is missing.
    Node *around = builder->current;
    if (isInDrawing(around) && !document->isDrawing && isAmong(tag, "p div span ul ol li dl table img br hr h1 h2 h3 h4 h5 h6 b i em strong small section article header footer nav main button input form pre blockquote center"))
        while (around->isSvg && around->parent) { around = around->parent; climbTo(builder, around); }
    int isSvg = strcmp(tag, "svg") == 0 || isInDrawing(around);
    if (isSvg) tag = drawnName(document, tag, drawnTags);
    int isForm = strcmp(tag, "form") == 0;
    if (isForm && builder->form) return readAttributes(document, NULL, from, end, &endsItself);     // there is none in another
    if (!isInDrawing(around)) { makeRoom(builder, tag); addTableParts(builder, tag); }
    Node *node = addNode(document, builder->current, NodeElement);
    node->name = tag;
    node->isSvg = isSvg;
    from = readAttributes(document, node, from, end, &endsItself);
    if (isForm) builder->form = node;
    if (!builder->isPart) addControl(document, node, builder->form);
    node->isSpent = builder->isPart;
    if (builder->reader) { if (isAmong(tag, "script link")) noteFound(builder->reader, node); else if (isAmong(tag, "img svg canvas input button hr")) noteSeen(builder->reader, node); }
    if (isSvg && endsItself) return from;
    if (isAmong(tag, "script style textarea title xmp iframe noembed noframes") || (pagesHaveScripts && strcmp(tag, "noscript") == 0)) {
        const char *close = findEndTag(from, end, tag);
        if (*from == '\n' && from < close && strcmp(tag, "textarea") == 0) from++;
        if (isAmong(tag, "textarea title")) addText(document, node, readText(document, from, close, 0));
        else if (!isAmong(tag, "iframe")) addNode(document, node, NodeText)->text = copyToPool(&document->pool, from, (size_t)(close - from));
        if (!builder->isPart) takeHeadElement(document, node);
        const char *after = close < end ? memchr(close, '>', (size_t)(end - close)) : NULL;
        return after ? after + 1 : end;
    }
    if (isAmong(tag, "area base br col embed hr img input link meta param source track wbr")) {
        fillElement(document, node);
        if (!builder->isPart) takeHeadElement(document, node);
        return from;
    }
    if (endsItself) for (around = node; around; around = around->parent) if (strcmp(around->name, "math") == 0) return from;
    if (isAmong(tag, "pre listing") && from < end && *from == '\n') from++;
    if (builder->depth < DEEPEST) { builder->current = node; builder->depth++; }
    return from;
}

static const char *closeTag(Builder *builder, const char *from, const char *end) {
    const char *name = from;
    int endsItself;
    while (from < end && !isBlank(*from) && *from != '>' && *from != '/') from++;
    const char *tag = smallNameIn(builder->document, name, (size_t)(from - name));
    if (builder->current->isSvg) tag = drawnName(builder->document, tag, drawnTags);
    from = readAttributes(builder->document, NULL, from, end, &endsItself);
    if (strcmp(tag, "head") == 0 && builder->current == builder->document->head) builder->current = builder->document->body;
    if (strcmp(tag, "br") == 0) addElement(builder->document, builder->current, "br");
    if (!*tag || isAmong(tag, "html head body")) return from;
    if (strcmp(tag, "form") == 0) builder->form = NULL;
    closeNearest(builder, tag, isAmong(tag, "table thead tbody tfoot tr td th caption") ? "" : strcmp(tag, "li") == 0 ? "ul ol" : "table td th");
    return from;
}

// Text as it is in the page, from here to the next tag.
static void takeText(Builder *builder, const char *from, const char *to) {
    if (builder->current == builder->document->head) {
        while (from < to && isBlank(*from)) from++;
        if (from == to) return;
        builder->current = builder->document->body;
    }
    const char *text = readText(builder->document, from, to, 0);
    addText(builder->document, builder->current, text);
    if (builder->reader && text[strspn(text, " \n\t\r\f")]) noteSeen(builder->reader, builder->current);
}

// Where a tag ends, whose name begins at `from`, as readAttributes finds it; NULL: that has not come yet.
static const char *endOfTag(const char *from, const char *end) {
    while (from < end && !isBlank(*from) && *from != '>' && *from != '/') from++;
    for (;;) {
        while (from < end && (isBlank(*from) || *from == '/')) from++;
        if (from == end) return NULL;
        if (*from == '>') return from + 1;
        from++;
        while (from < end && !isBlank(*from) && *from != '=' && *from != '>' && *from != '/') from++;
        while (from < end && isBlank(*from)) from++;
        if (from == end || *from != '=') continue;
        from++;
        while (from < end && isBlank(*from)) from++;
        if (from < end && (*from == '"' || *from == '\'')) {
            from = memchr(from + 1, *from, (size_t)(end - from - 1));
            if (!from) return NULL;
            from++;
        } else while (from < end && !isBlank(*from) && *from != '>') from++;
    }
}

// Whether all is here of the text that begins at `from` and of what follows it, so that readTags makes the same of it whatever comes.
static int isAllHere(const Builder *builder, const char *from, const char *end) {
    const char *tag = from, *after;
    for (;; tag++) {
        tag = memchr(tag, '<', (size_t)(end - tag));
        if (!tag || tag + 1 == end) return 0;
        if (isalpha((unsigned char)tag[1]) || strchr("/!?", tag[1])) break;
    }
    tag++;
    if (*tag == '!' || *tag == '?') {
        if (end - tag < 9) return 0;
        if (memcmp(tag, "!--", 3) == 0) { for (after = tag + 3; after < end; after++) if (*after == '>' && after[-1] == '-' && after[-2] == '-') return 1; return 0; }
        if (builder->current->isSvg && memcmp(tag, "![CDATA[", 8) == 0) { for (after = tag + 8; end - after >= 3; after++) if (memcmp(after, "]]>", 3) == 0) return 1; return 0; }
        return memchr(tag, '>', (size_t)(end - tag)) != NULL;
    }
    after = endOfTag(*tag == '/' ? tag + 1 : tag, end);
    if (!after || after == end) return 0;       // a line's end right behind a tag can belong to it
    if (*tag == '/') return 1;
    size_t length = 0;
    char name[16];
    while (length + 1 < sizeof name && !isBlank(tag[length]) && tag[length] != '>' && tag[length] != '/') { name[length] = (char)tolower((unsigned char)tag[length]); length++; }
    name[length] = 0;
    if (!isAmong(name, "script style textarea title xmp iframe noembed noframes noscript") || (strcmp(name, "noscript") == 0 && !pagesHaveScripts)) return 1;
    const char *close = findEndTag(after, end, name);
    return close < end && memchr(close, '>', (size_t)(end - close));
}

// isPartial: more is to come. How far it came: to the end, or to the first thing of which not all is there.
static const char *readTags(Builder *builder, const char *from, const char *end, int isPartial) {
    while (from < end) {
        if (isPartial && !isAllHere(builder, from, end)) return from;
        const char *tag = from;
        while ((tag = memchr(tag, '<', (size_t)(end - tag))) && !(tag + 1 < end && (isalpha((unsigned char)tag[1]) || strchr("/!?", tag[1])))) if (++tag == end) { tag = NULL; break; }
        if (!tag) tag = end;
        if (tag > from) takeText(builder, from, tag);
        if (tag == end) return end;
        from = tag + 1;
        if (*from == '/') from = closeTag(builder, from + 1, end);
        else if (isalpha((unsigned char)*from)) from = openTag(builder, from, end);
        else {
            int isComment = end - from >= 3 && memcmp(from, "!--", 3) == 0;
            if (builder->current->isSvg && end - from >= 8 && memcmp(from, "![CDATA[", 8) == 0) { // text as it is
                const char *close = from += 8;
                while (close < end && !(*close == ']' && end - close >= 3 && close[1] == ']' && close[2] == '>')) close++;
                addText(builder->document, builder->current, copyToPool(&builder->document->pool, from, (size_t)(close - from)));
                from = end - close >= 3 ? close + 3 : end;
                continue;
            }
            if (builder->document->isDrawing && *from == '!' && !isComment) { // names that are explained before a drawing begins
                const char *open = from;
                while (open < end && *open != '>' && *open != '[') open++;
                if (open < end && *open == '[') { const char *close = memchr(open, ']', (size_t)(end - open)); from = close ? close : end; }
            }
            const char *start = from += isComment ? 3 : 0;
            for (; from < end; from++) {
                if (*from == '>' && (!isComment || (from[-1] == '-' && from[-2] == '-'))) break;
            }
            if (isComment && pagesHaveScripts) // for scripts, which find places in a page by them
                addNode(builder->document, builder->current, NodeText)->comment = copyToPool(&builder->document->pool, start, from - start >= 2 ? (size_t)(from - start - 2) : 0);
            if (from < end) from++;
        }
    }
    return end;
}

// MARK: - Character sets

static int isUtf8(const char *bytes, size_t length) {
    for (const char *from = bytes, *end = bytes + length; from < end;) {
        const char *start = from;
        if (nextCharacter(&from) == 0xFFFD && from == start + 1 && end - from > 3) return 0;   // the last may be cut off
    }
    return 1;
}

// What the page itself says at its start, in a <meta>.
static int saysLatin(const char *bytes, size_t length) {
    char start[1025];
    if (length > sizeof start - 1) length = sizeof start - 1;
    for (size_t index = 0; index < length; index++) start[index] = bytes[index] ? (char)tolower((unsigned char)bytes[index]) : ' ';
    start[length] = 0;
    const char *charset = strstr(start, "charset=");
    if (!charset) return 0;
    charset += 8 + (charset[8] == '"' || charset[8] == '\'');
    return strncmp(charset, "iso-8859-1", 10) == 0 || strncmp(charset, "windows-1252", 12) == 0 || strncmp(charset, "latin1", 6) == 0;
}

static Buffer inUtf8(const char *bytes, size_t length, const char *charset) {
    Buffer text = { 0 };
    int isLatin = charset ? isAmong(charset, "iso-8859-1 iso-8859-15 windows-1252 latin1 us-ascii") : saysLatin(bytes, length);
    addToBuffer(&text, "", 0);
    if (length >= 3 && memcmp(bytes, "\xEF\xBB\xBF", 3) == 0) { bytes += 3; length -= 3; isLatin = 0; }
    if (!isLatin) {
        addToBuffer(&text, bytes, length);
        for (size_t index = 0; index < length; index++) if (!text.bytes[index]) text.bytes[index] = ' ';
        if (charset || isUtf8(text.bytes, length)) return text;
        text.length = 0;
    }
    for (size_t index = 0; index < length; index++) {
        unsigned character = (unsigned char)bytes[index];
        addCharacter(&text, character >= 0x80 && character < 0xA0 ? windowsCharacters[character - 0x80] : character ? character : ' ');
    }
    return text;
}

// MARK: - Changes, which scripts make
//
// What is taken out stays in the document's memory: a script may still have it.

Node *makeElement(Document *document, const char *name) {
    Node *node = addNode(document, NULL, NodeElement);
    node->name = nameIn(document, name, strlen(name));
    return node;
}
Node *makeText(Document *document, const char *text) {
    Node *node = addNode(document, NULL, NodeText);
    node->text = copyToPool(&document->pool, text, strlen(text));
    return node;
}
Node *makeComment(Document *document, const char *text) {
    Node *node = addNode(document, NULL, NodeText);
    node->comment = copyToPool(&document->pool, text, strlen(text));
    return node;
}

int isEmptyNode(const Node *node) { return node->kind == NodeText && !node->text[strspn(node->text, " \n\t\r\f")]; }

int isInDocument(const Document *document, const Node *node) {
    while (node->parent) node = node->parent;
    return node == document->root;
}

static void noteChange(Document *document, Node *node, enum ChangeKind kind, const char *name) {
    document->version++;
    if (document->wantsStyles == ChangedAll) return;
    for (int index = document->changedCount - 1, end = index - 8; index >= 0 && index > end; index--) { // the same again and again
        const NodeChange *before = &document->changed[index];
        if (before->node == node && before->kind == kind && before->name == name) return;
    }
    if (document->changedCount == CHANGED_LIMIT) { document->wantsStyles = ChangedAll; return; }
    document->changed[document->changedCount++] = (NodeChange){ node, name, kind };
    document->wantsStyles = ChangedSome;
}

void noteState(Document *document, const char *state, const Node *old, const Node *now) {
    const char *name = nameIn(document, state, strlen(state));
    if (!nameOf(name)->isAsked) return;     // no rule is about it
    int isInside = strcmp(state, ":hover") == 0 || strcmp(state, ":active") == 0 || strcmp(state, ":focus-within") == 0;
    for (int turn = 0; turn < 2; turn++) for (const Node *node = turn ? now : old; node; node = node->parent) {
        const Node *other = turn ? old : now;
        while (other && other != node) other = other->parent;
        if (other && isInside) break;       // from here on both are in the same
        noteChange(document, (Node *)node, ChangeName, name);
        if (!isInside) break;
    }
}

void noteStyles(Document *document, Node *node) { noteChange(document, node, ChangeAny, NULL); }

// Those that have come are among these, and rules can be about which one in it an element is.
static void noteContents(Document *document, Node *node) {
    document->version++;
    if (node->hasOthers || node->needsStyle || !node->style) return;     // it, or something it is in, has yet to get any style
    if (document->wantsStyles != ChangedAll && document->changedCount < CHANGED_LIMIT) node->hasOthers = 1;
    noteChange(document, node, ChangeContents, NULL);
}

// Something about its layout, or nothing but what scripts see.
static void noteLayout(Document *document) { document->version++; document->wantsLayout = 1; }

static int isSheetNode(const Node *node) { return isAmong(node->name, "style link title base"); }

// `node` with all that is in it comes to, or leaves, a place in the page.
static void noteMove(Document *document, Node *parent, Node *node, int isComing) {
    document->version++;
    if (!isInDocument(document, parent)) return;
    document->wantsLayout = 1;
    if (parent == document->root) for (Node *part = document->root->last; part; part = part->previous) { // the first of each; one that is gone stays known until there is another
        if (strcmp(part->name, "body") == 0) document->body = part;
        if (strcmp(part->name, "head") == 0) document->head = part;
    }
    for (Node *part = node; part; part = nodeAfter(part, node)) {
        part->needsStyle = isComing;
        if (part->kind != NodeElement) continue;
        if (isSheetNode(part)) document->hasMovedSheets = 1;
        if (isAmong(part->name, "input textarea select button option")) document->hasMovedControls = 1;
        if (isComing && strcmp(part->name, "script") == 0 && !part->isSpent) document->hasNewScripts = 1;
    }
    if (isSheetNode(parent)) document->hasMovedSheets = 1;
    if (strcmp(parent->name, "option") == 0) document->hasMovedControls = 1;
    noteContents(document, parent);
}

void removeNode(Document *document, Node *node) {
    Node *parent = node->parent;
    if (!parent) return;
    if (node->previous) node->previous->next = node->next; else parent->first = node->next;
    if (node->next) node->next->previous = node->previous; else parent->last = node->previous;
    noteMove(document, parent, node, 0);
    node->parent = node->previous = node->next = NULL;
}

void insertNode(Document *document, Node *parent, Node *node, Node *before) {
    if (before == node) before = node->next;
    removeNode(document, node);
    node->parent = parent;
    node->next = before;
    node->previous = before ? before->previous : parent->last;
    if (node->previous) node->previous->next = node; else parent->first = node;
    if (before) before->previous = node; else parent->last = node;
    noteMove(document, parent, node, 1);
}

void changeText(Document *document, Node *node, const char *text, size_t length) {
    const char *copy = copyToPool(&document->pool, text, length);
    if (node->comment) { node->comment = copy; return; }
    node->text = copy;
    if (!node->parent) return;
    noteLayout(document);
    if (isSheetNode(node->parent)) document->hasMovedSheets = 1;
    if (isAmong(node->parent->name, "option textarea")) document->hasMovedControls = 1;
}

static int isAmongNames(const char *name, const char *const *names, int count) {
    for (int index = 0; index < count; index++) if (names[index] == name) return 1;
    return 0;
}

void changeAttribute(Document *document, Node *node, const char *name, const char *value) {
    // Attributes that say what an element looks like, and those of tables that say it of their cells.
    static const char hints[] = "style bgcolor color text align valign width height size face type nowrap clear border cellspacing cellpadding", ofCells[] = "border cellpadding valign";
    const char *before = attributeOf(node, name), *old[64], *oldIdentity = node->identity;
    if (before == value || (before && value && strcmp(before, value) == 0)) return;
    int isClass = strcmp(name, "class") == 0, isIdentity = strcmp(name, "id") == 0, oldCount = node->classCount;
    if (isClass) { if (oldCount <= 64) memcpy(old, node->classes, (size_t)oldCount * sizeof *old); node->classCount = 0; }
    if (isIdentity) node->identity = NULL;
    setAttribute(document, node, name, value);
    document->version++;
    if (isAmong(node->name, "img input") && isAmong(name, "alt value type")) { // what is drawn in them
        node->first = node->last = NULL;
        fillElement(document, node);
        noteChange(document, node, ChangeOwn, NULL);
        document->wantsLayout = 1;
    }
    if (isAmong(name, "src srcset sizes data-src media crossorigin loading") || node->isSvg) node->hasChosenImage = 0;
    if (node->image && node->image->canvas && isAmong(name, "width height")) sizeCanvas(document, node);
    if (!isInDocument(document, node)) return;
    const char *known = nameIn(document, name, strlen(name));
    if (isClass && oldCount > 64) noteStyles(document, node);
    else if (isClass) {
        for (int index = 0; index < oldCount; index++) if (!isAmongNames(old[index], node->classes, node->classCount)) noteChange(document, node, ChangeName, old[index]);
        for (int index = 0; index < node->classCount; index++) if (!isAmongNames(node->classes[index], old, oldCount)) noteChange(document, node, ChangeName, node->classes[index]);
    }
    if (isIdentity && oldIdentity) noteChange(document, node, ChangeName, oldIdentity);
    if (isIdentity && node->identity) noteChange(document, node, ChangeName, node->identity);
    if (nameOf(known)->isAsked) noteChange(document, node, ChangeName, known);
    if (isAmong(node->name, "table tr") && isAmong(name, ofCells)) noteStyles(document, node);
    else if (node->isSvg || isAmong(name, hints)) noteChange(document, node, ChangeOwn, NULL);
    if (node->isSvg || isAmong(name, "src srcset sizes rows cols colspan rowspan start value type width height placeholder alt label data-src size open")) document->wantsLayout = 1;
    if (isAmong(node->name, "style link")) document->hasMovedSheets = 1;
    if (node->control || strcmp(node->name, "option") == 0) document->hasMovedControls = 1;
}

static void setTemplatesAside(Document *document, Node *root);

Node *readPart(Document *document, const char *html, size_t length, int isSvg) {
    Node *part = makeElement(document, "#document-fragment");
    part->isSvg = isSvg;
    Builder builder = { document, part, NULL, 0, 1, NULL };
    readTags(&builder, html, html + length, 0);
    setTemplatesAside(document, part);
    return part;
}

// MARK: XML

#define XML_DEEPEST 512
static const char *passBlanks(const char *from, const char *end) { while (from < end && isBlank(*from)) from++; return from; }
static const char *endOfXmlName(const char *from, const char *end) { while (from < end && !isBlank(*from) && !strchr("/>=<\"'&", *from)) from++; return from; }
static const char *placeAfter(const char *from, const char *end, const char *mark) { // NULL: it is not there
    size_t length = strlen(mark);
    for (; (from = memchr(from, *mark, (size_t)(end - from))) && (size_t)(end - from) >= length; from++) if (memcmp(from, mark, length) == 0) return from + length;
    return NULL;
}

// The nodes are as those of drawings: their names are as they were written.
Node *readXml(Document *document, const char *text, size_t length) {
    const char *from = text, *end = text + length, *next;
    Node *part = makeElement(document, "#document-fragment"), *current = part;
    int depth = 0, hasRoot = 0;
    part->isSvg = 1;
    if (length >= 3 && memcmp(from, "\xEF\xBB\xBF", 3) == 0) from += 3;
    while (from < end) {
        if (*from != '<') {
            next = memchr(from, '<', (size_t)(end - from));
            if (!next) next = end;
            if (current != part) addText(document, current, readText(document, from, next, 0));
            else if (passBlanks(from, next) != next) return NULL;
            from = next;
            continue;
        }
        size_t left = (size_t)(end - from);
        if (left >= 4 && memcmp(from, "<!--", 4) == 0) {
            if (!(next = placeAfter(from + 4, end, "-->"))) return NULL;
            addNode(document, current, NodeText)->comment = copyToPool(&document->pool, from + 4, (size_t)(next - 3 - from - 4));
        } else if (left >= 9 && memcmp(from, "<![CDATA[", 9) == 0) {
            if (current == part || !(next = placeAfter(from + 9, end, "]]>"))) return NULL;
            addText(document, current, copyToPool(&document->pool, from + 9, (size_t)(next - 3 - from - 9)));
        } else if (left >= 2 && from[1] == '?') {
            if (!(next = placeAfter(from + 2, end, "?>"))) return NULL;
        } else if (left >= 2 && from[1] == '!') { // what kind of document it is, which may explain names in brackets
            int inside = 0;
            for (next = from; next < end && (*next != '>' || inside); next++) inside += *next == '[' ? 1 : *next == ']' ? -1 : 0;
            if (next++ == end || hasRoot) return NULL;
        } else if (left >= 2 && from[1] == '/') {
            next = endOfXmlName(from + 2, end);
            size_t own = (size_t)(next - from - 2);
            if (current == part || strlen(current->name) != own || memcmp(current->name, from + 2, own) != 0) return NULL;
            next = passBlanks(next, end);
            if (next == end || *next++ != '>') return NULL;
            current = current->parent;
            depth--;
        } else {
            next = endOfXmlName(from + 1, end);
            if (next == from + 1 || (current == part && hasRoot) || depth == XML_DEEPEST) return NULL;
            Node *node = addNode(document, current, NodeElement);
            node->name = nameIn(document, from + 1, (size_t)(next - from - 1));
            node->isSvg = hasRoot = 1;
            for (;;) {
                const char *name = passBlanks(next, end), *nameEnd = endOfXmlName(name, end), *value = passBlanks(nameEnd, end);
                next = name;
                if (name == end) return NULL;
                if (*name == '>' || *name == '/') break;
                if (nameEnd == name || name == from + 1 || !isBlank(name[-1]) || value == end || *value != '=') return NULL;
                value = passBlanks(value + 1, end);
                if (value == end || (*value != '"' && *value != '\'')) return NULL;
                next = memchr(value + 1, *value, (size_t)(end - value - 1));
                const char *known = nameIn(document, name, (size_t)(nameEnd - name));
                if (!next || attributeOf(node, known)) return NULL;
                addAttribute(document, node, known, readText(document, value + 1, next++, 1));
            }
            int isEmpty = *next == '/';
            next += isEmpty;
            if (next == end || *next++ != '>') return NULL;
            if (!isEmpty) { current = node; depth++; }
        }
        from = next;
    }
    return hasRoot && current == part ? part : NULL;
}

Node *copyNode(Document *document, const Node *node, int isDeep) {
    Node *copy = addNode(document, NULL, node->kind);
    copy->name = node->name;
    copy->text = node->text;
    copy->comment = node->comment;
    copy->isSpent = node->isSpent;
    copy->isSvg = node->isSvg;
    for (const Attribute *attribute = node->attributes; attribute; attribute = attribute->next) addAttribute(document, copy, attribute->name, attribute->value);
    if (node->contents) copy->contents = copyNode(document, node->contents, 1);
    if (isDeep) for (const Node *child = node->first; child; child = child->next) {
        Node *inside = copyNode(document, child, 1);
        inside->parent = copy;
        inside->previous = copy->last;
        if (copy->last) copy->last->next = inside; else copy->first = inside;
        copy->last = inside;
    }
    return copy;
}

// Sheets in the order their elements have now; those that were read already stay as they are.
void renewSheets(Document *document) {
    SheetSource *old = document->sheets, *list = NULL, **end = &list;
    document->hasMovedSheets = 0;
    document->hasOtherSheets = 1;
    for (Node *node = document->root; node; node = nodeAfter(node, document->root)) {
        if (!isAmong(node->name, "style link")) { if (strcmp(node->name, "title") == 0 && node->parent == document->head) document->title = node->first ? node->first->text : ""; continue; }
        Buffer text = { 0 };
        addToBuffer(&text, "", 0);
        if (*node->name == 's') for (const Node *part = node->first; part; part = part->next) addToBuffer(&text, part->text ? part->text : "", part->text ? strlen(part->text) : 0);
        if (node->addedRules) addToBuffer(&text, node->addedRules, strlen(node->addedRules));
        SheetSource **first = &old, **place = &old;     // the imports of one are in front of it
        for (; *place && (*place)->link != node; place = &(*place)->next) if ((*place)->link) first = &(*place)->next;
        SheetSource *found = *place, *wanted = sheetOf(document, node);
        int isSame = found && wanted && (*node->name == 's' ? strcmp(found->text ? found->text : "", text.bytes) == 0 : !found->address || !found->reference || strcmp(found->reference, attributeOf(node, "href")) == 0);
        if (isSame) {
            found->media = attributeOf(node, "media");
            found->isOff = node->isOff;
            *end = *first == found ? found : *first;
            *first = found->next;
            end = &found->next;
            *end = NULL;
        } else if (wanted) {
            if (*node->name == 's') wanted->text = copyToPool(&document->pool, text.bytes, text.length);
            wanted->isOff = node->isOff;
            *end = wanted;
            end = &wanted->next;
        }
        freeBuffer(&text);
    }
    document->sheets = list;
    for (SheetSource *sheet = list; sheet; sheet = sheet->next) if (sheet->text && sheet->link && !sheet->hasImports) findImports(document, sheet);
}

static void addEscaped(Buffer *text, const char *added, int isAttribute) {
    for (; *added; added++) {
        if (*added == '&') addToBuffer(text, "&amp;", 5);
        else if (*added == '\xC2' && added[1] == '\xA0') { addToBuffer(text, "&nbsp;", 6); added++; }
        else if (*added == '"' && isAttribute) addToBuffer(text, "&quot;", 6);
        else if (*added == '<' && !isAttribute) addToBuffer(text, "&lt;", 4);
        else if (*added == '>' && !isAttribute) addToBuffer(text, "&gt;", 4);
        else addToBuffer(text, added, 1);
    }
}

static void writeAttributes(const Attribute *attribute, Buffer *text) { // they are kept from the last to the first
    if (!attribute) return;
    writeAttributes(attribute->next, text);
    addToBuffer(text, " ", 1);
    addToBuffer(text, attribute->name, strlen(attribute->name));
    addToBuffer(text, "=\"", 2);
    addEscaped(text, attribute->value, 1);
    addToBuffer(text, "\"", 1);
}

void writeHtml(const Node *node, int isInside, Buffer *text) {
    if (node->comment) { addToBuffer(text, "<!--", 4); addToBuffer(text, node->comment, strlen(node->comment)); addToBuffer(text, "-->", 3); return; }
    if (node->kind == NodeText) {
        if (node->parent && isAmong(node->parent->name, "script style xmp noembed noframes noscript")) addToBuffer(text, node->text, strlen(node->text)); else addEscaped(text, node->text, 0);
        return;
    }
    int isTag = !isInside && node->name[0] != '#';
    if (isTag) {
        addToBuffer(text, "<", 1);
        addToBuffer(text, node->name, strlen(node->name));
        writeAttributes(node->attributes, text);
        addToBuffer(text, ">", 1);
    }
    if (!node->isSvg && isAmong(node->name, "area base br col embed hr img input link meta param source track wbr")) return;
    for (const Node *child = node->contents ? node->contents->first : node->first; child; child = child->next) writeHtml(child, 0, text);
    if (isTag) { addToBuffer(text, "</", 2); addToBuffer(text, node->name, strlen(node->name)); addToBuffer(text, ">", 1); }
}

// MARK: - Whole documents

static Document *startDocument(void) {
    Pool pool = { 0 };
    Document *document = takeFromPool(&pool, sizeof *document);
    document->pool = pool;
    document->title = "";
    document->root = addElement(document, NULL, "html");
    document->head = addElement(document, document->root, "head");
    document->body = addElement(document, document->root, "body");
    return document;
}

// What is in a <template> is not in the page: a script takes it from there.
static void setTemplatesAside(Document *document, Node *root) {
    for (Node *node = root, *next; pagesHaveScripts && node; node = next) {
        if (strcmp(node->name, "template") == 0 && node->first && !node->contents) {
            node->contents = addNode(document, NULL, NodeElement);
            node->contents->name = nameIn(document, "#document-fragment", 18);
            node->contents->first = node->first;
            node->contents->last = node->last;
            for (Node *child = node->first; child; child = child->next) child->parent = node->contents;
            node->first = node->last = NULL;
            setTemplatesAside(document, node->contents);
        }
        next = nodeAfter(node, root);
    }
}

#define KIND_WITHIN 2000            // bytes in which a page says that it is HTML
static int saysItIsHtml(const char *bytes, size_t length) {
    for (size_t at = 0; at + 9 < length && at < KIND_WITHIN; at++) if (bytes[at] == '<' && bytes[at + 1] == '!' && (bytes[at + 2] | 32) == 'd' && (bytes[at + 5] | 32) == 't') return 1;
    return 0;
}

static Document *readInto(Document *document, const char *bytes, size_t length, const char *charset) {
    document->isOld = !document->isDrawing && !saysItIsHtml(bytes, length);
    Builder builder = { document, document->head, NULL, 0, 0, NULL };
    Buffer text = inUtf8(bytes, length, charset);
    readTags(&builder, text.bytes, text.bytes + text.length, 0);
    freeBuffer(&text);
    setTemplatesAside(document, document->root);
    finishControls(document);
    return document;
}

Document *readDocument(const char *bytes, size_t length, const char *charset) { return readInto(startDocument(), bytes, length, charset); }

// MARK: As it comes

struct PageReader {
    Document *document;
    Builder builder;
    Buffer raw, text;               // before it is known in which characters it is, and what is not in the document yet, from `place` on
    size_t place;
    char charset[64];               // that the server said, or ""
    enum { CharactersUnknown, CharactersUtf8, CharactersLatin } characters;
    int hasBegun;
    Node **found;
    int foundCount, foundPlace;
    Control *open;
};

static void noteFound(PageReader *reader, Node *node) { reader->found = growList(reader->found, reader->foundCount, sizeof *reader->found); reader->found[reader->foundCount++] = node; }
static void noteSeen(PageReader *reader, const Node *around) {
    for (; around && !reader->hasBegun; around = around->parent) { if (isAmong(around->name, "template noscript head script style")) return; if (around == reader->document->body) reader->hasBegun = 1; }
}

PageReader *startReading(const char *charset) {
    PageReader *reader = calloc(1, sizeof *reader);
    if (!reader) return NULL;
    if (charset) strncpy(reader->charset, charset, sizeof reader->charset - 1);
    reader->document = startDocument();
    reader->builder = (Builder){ reader->document, reader->document->head, NULL, 0, 0, reader };
    return reader;
}

static void addAsUtf8(PageReader *reader, const char *bytes, size_t length) {
    Buffer *text = &reader->text;
    if (reader->characters == CharactersUtf8) {
        size_t start = text->length;
        addToBuffer(text, bytes, length);
        for (char *at = text->bytes + start, *end = at + length; at < end; at++) if (!*at) *at = ' ';
    } else for (size_t index = 0; index < length; index++) {
        unsigned character = (unsigned char)bytes[index];
        addCharacter(text, character >= 0x80 && character < 0xA0 ? windowsCharacters[character - 0x80] : character ? character : ' ');
    }
}

// Whether it is known now in which characters it is. If neither the server nor the page says so, it is only when all of it is here.
static int findCharacters(PageReader *reader, int isEnd) {
    static const char latin[] = "iso-8859-1 iso-8859-15 windows-1252 latin1 us-ascii";
    Buffer *raw = &reader->raw;
    int isHtml = saysItIsHtml(raw->bytes, raw->length), hasMark = raw->length >= 3 && memcmp(raw->bytes, "\xEF\xBB\xBF", 3) == 0;
    if (!isEnd && (raw->length < 3 || (!isHtml && raw->length < KIND_WITHIN + 10))) return 0;
    if (hasMark) reader->characters = CharactersUtf8;
    else if (reader->charset[0]) reader->characters = isAmong(reader->charset, latin) ? CharactersLatin : CharactersUtf8;
    else {
        char start[1025];
        size_t length = raw->length < sizeof start - 1 ? raw->length : sizeof start - 1;
        for (size_t index = 0; index < length; index++) start[index] = raw->bytes[index] ? (char)tolower((unsigned char)raw->bytes[index]) : ' ';
        start[length] = 0;
        const char *said = strstr(start, "charset=");
        if (!isEnd && (!said || strlen(said) < 32)) return 0;
        if (saysLatin(raw->bytes, raw->length)) reader->characters = CharactersLatin;
        else if (!isEnd) reader->characters = CharactersUtf8;
        else { // all of it says what it is
            reader->text = inUtf8(raw->bytes, raw->length, NULL);
            raw->length = 0;
            reader->characters = CharactersUtf8;
        }
    }
    reader->document->isOld = !isHtml;
    size_t from = hasMark && raw->length ? 3 : 0;
    addAsUtf8(reader, raw->bytes + from, raw->length - from);
    freeBuffer(raw);
    return 1;
}

int readOn(PageReader *reader, const char *bytes, size_t length, int isEnd) {
    Document *document = reader->document;
    Buffer *text = &reader->text;
    struct { Node *node, *last; } open[DEEPEST + 8];
    int openCount = 0, isKnown = reader->characters != CharactersUnknown;
    addToBuffer(text, "", 0);
    if (isKnown) addAsUtf8(reader, bytes, length);
    else { addToBuffer(&reader->raw, bytes, length); if (!findCharacters(reader, isEnd)) return 0; }
    // Something new is in what is open now, or in what comes with it.
    open[openCount].node = document->body; open[openCount].last = document->body->last; openCount++;
    for (Node *node = reader->builder.current; node && openCount < DEEPEST + 8; node = node->parent) if (node != document->body) { open[openCount].node = node; open[openCount].last = node->last; openCount++; }
    SheetSource *lastSheet = document->sheets;
    while (lastSheet && lastSheet->next) lastSheet = lastSheet->next;
    if (reader->open) reader->open->label = NULL;
    const char *start = text->bytes + reader->place, *end = readTags(&reader->builder, start, text->bytes + text->length, !isEnd);
    reader->place += (size_t)(end - start);
    if (reader->place > 65536 || reader->place == text->length) { memmove(text->bytes, text->bytes + reader->place, text->length - reader->place + 1); text->length -= reader->place; reader->place = 0; }
    reader->open = finishNewControls(document, reader->builder.current);
    if (isEnd) setTemplatesAside(document, document->root);
    if (document->root->style) {
        for (int index = 0; index < openCount; index++) if (open[index].node->last != open[index].last) { noteContents(document, open[index].node); document->wantsLayout = 1; }
        if (lastSheet ? lastSheet->next != NULL : document->sheets != NULL) document->hasOtherSheets = 1;
    }
    return end > start;
}

Document *pageOf(const PageReader *reader) { return reader->document; }
int hasBegun(const PageReader *reader) { return reader->hasBegun; }
Node *nextFound(PageReader *reader) { return reader->foundPlace < reader->foundCount ? reader->found[reader->foundPlace++] : NULL; }

void endReading(PageReader *reader) {
    if (!reader) return;
    freeBuffer(&reader->raw);
    freeBuffer(&reader->text);
    free(reader->found);
    free(reader);
}

// A drawing can begin with names for pieces of text that come again and again: <!ENTITY name "text">.
#define NAMED_LIMIT 64
#define LONGEST_DRAWING (24u << 20)     // with all of them put in, however often they are in each other

static Buffer withNamedPieces(const char *bytes, size_t length) {
    struct { const char *name, *text; size_t nameLength, length; } pieces[NAMED_LIMIT];
    const char *end = bytes + length, *from = bytes, *body = bytes;
    Buffer text = { 0 };
    int count = 0;
    for (; count < NAMED_LIMIT && (from = memchr(from, '<', (size_t)(end - from))); from++) {
        if (end - from > 4 && isalpha((unsigned char)from[1])) break;       // the drawing itself
        if (end - from < 10 || memcmp(from, "<!ENTITY", 8) != 0) continue;
        const char *name = from + 8;
        while (name < end && isBlank(*name)) name++;
        const char *after = name;
        while (after < end && !isBlank(*after) && *after != '>') after++;
        const char *open = after;
        while (open < end && isBlank(*open)) open++;
        if (open == end || (*open != '"' && *open != '\'')) continue;
        const char *close = memchr(open + 1, *open, (size_t)(end - open - 1));
        if (!close) break;
        pieces[count].name = name;
        pieces[count].nameLength = (size_t)(after - name);
        pieces[count].text = open + 1;
        pieces[count++].length = (size_t)(close - open - 1);
        body = from = close;
    }
    if (count) for (const char *mark; text.length < LONGEST_DRAWING && (mark = memchr(body, '&', (size_t)(end - body)));) {
        int found = 0;
        addToBuffer(&text, body, (size_t)(mark - body));
        while (found < count && !((size_t)(end - mark) > pieces[found].nameLength + 1 && memcmp(mark + 1, pieces[found].name, pieces[found].nameLength) == 0 && mark[1 + pieces[found].nameLength] == ';')) found++;
        if (found < count) { addToBuffer(&text, pieces[found].text, pieces[found].length); body = mark + pieces[found].nameLength + 2; }
        else { addToBuffer(&text, "&", 1); body = mark + 1; }
    }
    if (text.length < LONGEST_DRAWING) addToBuffer(&text, body, (size_t)(end - body));
    return text;
}

Document *readDrawingFile(const char *bytes, size_t length) {
    Document *document = startDocument();
    document->isDrawing = 1;
    Buffer text = withNamedPieces(bytes, length);
    readInto(document, text.bytes, text.length, "utf-8");
    freeBuffer(&text);
    return document;
}

Document *readPlainText(const char *bytes, size_t length, const char *title) {
    Document *document = startDocument();
    Buffer text = inUtf8(bytes, length, NULL);
    document->title = copyToPool(&document->pool, title, strlen(title));
    addText(document, addElement(document, document->body, "pre"), readText(document, "", "", 0));
    addText(document, document->body->first, copyToPool(&document->pool, text.bytes, text.length));
    freeBuffer(&text);
    return document;
}

void freeDocument(Document *document) {
    if (!document) return;
    forgetStyles(document);
    emptyPool(&document->sheetPool);
    freeImages(document);
    freeFonts(document);
    freeMotions(document);
    freeControls(document);
    emptyPool(&document->layoutPool);
    emptyPool(&document->linesPool);
    emptyPool(&document->stylePool);
    Pool pool = document->pool;     // the document itself is in it
    emptyPool(&pool);
}
