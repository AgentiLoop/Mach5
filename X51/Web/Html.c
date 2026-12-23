// HTML: from the bytes of a page to its tree of elements. Pages with mistakes in them get a
// tree too; the most usual ones, tags that were never closed, one that is as it was meant.
#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define DEEPEST 400         // elements in elements; what is deeper stays beside its parent

// MARK: - Names

typedef struct Name { struct Name *next; size_t length; char text[]; } Name;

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

// Text as it is meant, in the document's memory. Letters that are two in one become two:
// Meridian does not have them.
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

static const char *splitLetters(Document *document, const char *text) {
    static const struct { const char *one, *two; } pairs[] = {
        { "\xC3\xA6", "ae" }, { "\xC3\x86", "AE" }, { "\xC5\x93", "oe" }, { "\xC5\x92", "OE" }, { "\xE2\x84\xA2", "TM" }, { "\xEF\xAC\x81", "fi" }, { "\xEF\xAC\x82", "fl" }
    };
    for (size_t index = 0; index < sizeof pairs / sizeof pairs[0]; index++) {
        while (strstr(text, pairs[index].one)) {
            Buffer changed = { 0 };
            for (const char *place; (place = strstr(text, pairs[index].one)); text = place + strlen(pairs[index].one)) {
                addToBuffer(&changed, text, (size_t)(place - text));
                addToBuffer(&changed, pairs[index].two, 2);
            }
            addToBuffer(&changed, text, strlen(text));
            text = copyToPool(&document->pool, changed.bytes, changed.length);
            freeBuffer(&changed);
        }
    }
    return text;
}

// MARK: - The tree

static Node *addNode(Document *document, Node *parent, enum NodeKind kind) {
    Node *node = takeFromPool(&document->pool, sizeof *node);
    node->kind = kind;
    node->name = "";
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
    if (*text) addNode(document, parent, NodeText)->text = splitLetters(document, text);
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

typedef struct { Document *document; Node *current, *form; int depth; } Builder;     // form: the open one, wherever its tags are

static void climbTo(Builder *builder, Node *node) { while (builder->current != node) { builder->current = builder->current->parent; builder->depth--; } }

// Ends the nearest element of those in `closed` unless one of `limits` is around the place before.
static int closeNearest(Builder *builder, const char *closed, const char *limits) {
    for (Node *node = builder->current; node != builder->document->body && node != builder->document->head; node = node->parent) {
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

static void addAttribute(Document *document, Node *node, const char *name, const char *value) {
    Attribute *attribute = takeFromPool(&document->pool, sizeof *attribute);
    attribute->name = name;
    attribute->value = value;
    attribute->next = node->attributes;
    node->attributes = attribute;
    if (strcmp(name, "id") == 0 && *value) node->identity = nameIn(document, value, strlen(value));
    if (strcmp(name, "class") == 0) {
        node->classCount = 0;
        node->classes = takeFromPool(&document->pool, (strlen(value) / 2 + 1) * sizeof *node->classes);
        for (const char *from = value; *from;) {
            const char *to = from;
            while (*to && !isBlank(*to)) to++;
            if (to > from) node->classes[node->classCount++] = nameIn(document, from, (size_t)(to - from));
            from = *to ? to + 1 : to;
        }
    }
}

void setAttribute(Document *document, Node *node, const char *name, const char *value) {
    Attribute **place = &node->attributes;
    while (*place && strcmp((*place)->name, name) != 0) place = &(*place)->next;
    if (*place) *place = (*place)->next;
    if (value) addAttribute(document, node, nameIn(document, name, strlen(name)), copyToPool(&document->pool, value, strlen(value)));
}

// Reads the attributes of a tag; where the tag ends.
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

static void takeHeadElement(Document *document, Node *node) {
    if (strcmp(node->name, "meta") == 0) takeRefresh(document, node);
    if (strcmp(node->name, "title") == 0 && !*document->title && node->first && (node->parent == document->head || node->parent == document->body)) document->title = node->first->text;
    if (strcmp(node->name, "base") == 0 && !document->base) document->base = attributeOf(node, "href");
    const char *relation = attributeOf(node, "rel"), *text = NULL;
    int isLink = strcmp(node->name, "link") == 0 && relation && attributeOf(node, "href") && !attributeOf(node, "disabled");
    if (isLink) { // of the kinds it says, stylesheet but not an alternate one
        char small[64];
        size_t length = 0;
        for (; relation[length] && length + 1 < sizeof small; length++) small[length] = (char)tolower((unsigned char)relation[length]);
        small[length] = 0;
        isLink = isAmong("stylesheet", small) && !isAmong("alternate", small);
    }
    if (strcmp(node->name, "style") == 0) text = node->first ? node->first->text : "";
    if (!isLink && !text) return;
    SheetSource *sheet = takeFromPool(&document->pool, sizeof *sheet), **place = &document->sheets;
    sheet->text = text;
    sheet->link = node;
    sheet->media = attributeOf(node, "media");
    while (*place) place = &(*place)->next;
    *place = sheet;
}

static const char *openTag(Builder *builder, const char *from, const char *end) {
    Document *document = builder->document;
    const char *name = from;
    int endsItself;
    while (from < end && !isBlank(*from) && *from != '>' && *from != '/') from++;
    const char *tag = smallNameIn(document, name, (size_t)(from - name));
    if (isAmong(tag, "html head body")) {
        if (strcmp(tag, "body") == 0 && builder->current == document->head) builder->current = document->body;
        return readAttributes(document, strcmp(tag, "html") == 0 ? document->root : strcmp(tag, "head") == 0 ? document->head : document->body, from, end, &endsItself);
    }
    if (builder->current == document->head && !isAmong(tag, "title style link meta base script noscript template")) builder->current = document->body;
    int isForm = strcmp(tag, "form") == 0;
    if (isForm && builder->form) return readAttributes(document, NULL, from, end, &endsItself);     // there is none in another
    makeRoom(builder, tag);
    Node *node = addNode(document, builder->current, NodeElement);
    node->name = tag;
    from = readAttributes(document, node, from, end, &endsItself);
    if (isForm) builder->form = node;
    addControl(document, node, builder->form);
    if (isAmong(tag, "script style textarea title xmp iframe noembed noframes")) {
        const char *close = findEndTag(from, end, tag);
        if (*from == '\n' && from < close && strcmp(tag, "textarea") == 0) from++;
        if (isAmong(tag, "textarea title")) addText(document, node, readText(document, from, close, 0));
        else if (!isAmong(tag, "iframe")) addNode(document, node, NodeText)->text = copyToPool(&document->pool, from, (size_t)(close - from));
        takeHeadElement(document, node);
        const char *after = close < end ? memchr(close, '>', (size_t)(end - close)) : NULL;
        return after ? after + 1 : end;
    }
    if (isAmong(tag, "area base br col embed hr img input link meta param source track wbr")) {
        fillElement(document, node);
        takeHeadElement(document, node);
        return from;
    }
    if (endsItself) for (Node *around = node; around; around = around->parent) if (isAmong(around->name, "svg math")) return from;
    if (isAmong(tag, "pre listing") && from < end && *from == '\n') from++;
    if (builder->depth < DEEPEST) { builder->current = node; builder->depth++; }
    return from;
}

static const char *closeTag(Builder *builder, const char *from, const char *end) {
    const char *name = from;
    int endsItself;
    while (from < end && !isBlank(*from) && *from != '>' && *from != '/') from++;
    const char *tag = smallNameIn(builder->document, name, (size_t)(from - name));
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
    addText(builder->document, builder->current, readText(builder->document, from, to, 0));
}

static void readTags(Builder *builder, const char *from, const char *end) {
    while (from < end) {
        const char *tag = from;
        while ((tag = memchr(tag, '<', (size_t)(end - tag))) && !(tag + 1 < end && (isalpha((unsigned char)tag[1]) || strchr("/!?", tag[1])))) if (++tag == end) { tag = NULL; break; }
        if (!tag) tag = end;
        if (tag > from) takeText(builder, from, tag);
        if (tag == end) return;
        from = tag + 1;
        if (*from == '/') from = closeTag(builder, from + 1, end);
        else if (isalpha((unsigned char)*from)) from = openTag(builder, from, end);
        else {
            int isComment = end - from >= 3 && memcmp(from, "!--", 3) == 0;
            for (from += isComment ? 3 : 0; from < end; from++) {
                if (*from == '>' && (!isComment || (from[-1] == '-' && from[-2] == '-'))) break;
            }
            if (from < end) from++;
        }
    }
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

Document *readDocument(const char *bytes, size_t length, const char *charset) {
    Document *document = startDocument();
    Builder builder = { document, document->head, NULL, 0 };
    Buffer text = inUtf8(bytes, length, charset);
    readTags(&builder, text.bytes, text.bytes + text.length);
    freeBuffer(&text);
    finishControls(document);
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
    freeImages(document);
    freeControls(document);
    emptyPool(&document->layoutPool);
    emptyPool(&document->stylePool);
    Pool pool = document->pool;     // the document itself is in it
    emptyPool(&pool);
}
