// Markdown (CommonMark, with tables and ~~struck out~~ words) as rows of text, broken between words.
// What it does not know stays as it was written.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Rows.h"

typedef struct { const char *text; int length; } Line;      // without its end, and without what the blocks around it have before it
typedef struct { int isNumbered, next; } List;
#define MOST_LISTS 16
#define MOST_STYLES 32
#define MOST_NAMES 64
typedef struct {
    Rows *rows;
    int width;
    Row words;                      // of the paragraph that is being put together
    X51ScreenStyle styles[MOST_STYLES];
    int links[MOST_STYLES], styleCount;
    List lists[MOST_LISTS];
    int listCount, quoteCount, depth;
    char marker[16];                // of a list, before the first row of what follows
    int hasMarker, needsGap, isTight;
    struct { Line name, address; } names[MOST_NAMES];      // [name]: address
    int nameCount;
} Renderer;

static const X51ScreenStyle plain = { 0, 0, 0 }, quiet = { X51_PALETTE(8), 0, 0 }, codeStyle = { X51_PALETTE(3), 0, 0 };

static int isBlankLine(Line line) { for (int index = 0; index < line.length; index++) if (line.text[index] != ' ') return 0; return 1; }
static int indentOf(Line line) { int count = 0; while (count < line.length && line.text[count] == ' ') count++; return count; }
static Line cutStart(Line line, int count) { if (count > line.length) count = line.length; return (Line){ line.text + count, line.length - count }; }
static Line trim(Line line) { line = cutStart(line, indentOf(line)); while (line.length && line.text[line.length - 1] == ' ') line.length--; return line; }
static int isDigit(char character) { return character >= '0' && character <= '9'; }
static int isLetter(char character) { return (character | 32) >= 'a' && (character | 32) <= 'z'; }
static int isPunctuation(char character) { return character > ' ' && character < 127 && !isDigit(character) && !isLetter(character); }

// MARK: - Rows

static void addIndent(const Renderer *renderer, Row *row, int listCount) {
    for (int index = 0; index < renderer->quoteCount; index++) addWords(row, "│ ", plain);
    for (int index = 0; index < listCount; index++) addWords(row, "  ", plain);
}
static int indentWidth(const Renderer *renderer) { return 2 * (renderer->quoteCount + renderer->listCount); }

static void addGap(Renderer *renderer) {
    if (renderer->needsGap && renderer->rows->count) addRow(renderer->rows);
    renderer->needsGap = 0;
}

static void addMarkerRow(Renderer *renderer, Row *row) {
    addIndent(renderer, row, renderer->listCount - renderer->hasMarker);
    if (renderer->hasMarker) addWords(row, renderer->marker, plain);
    renderer->hasMarker = 0;
}

// Puts what there is into rows.
static void endWords(Renderer *renderer) {
    Row *words = &renderer->words;
    const char *text = x51TextOf(&words->text);
    size_t place = 0, length = words->text.length;
    if (!length) return;
    Row *row = addRow(renderer->rows);
    addMarkerRow(renderer, row);
    int used = widthOf(x51TextOf(&row->text), row->text.length), isEmpty = 1;
    while (place < length) {
        size_t end = place, next;
        while (end < length && text[end] != ' ') end++;
        for (next = end; next < length && text[next] == ' ';) next++;
        int width = widthOf(text + place, end - place);
        if (!isEmpty && used + width > renderer->width) {
            row = addRow(renderer->rows);
            addIndent(renderer, row, renderer->listCount);
            used = indentWidth(renderer);
            isEmpty = 1;
        }
        // One that is longer than a row is cut.
        while (used + width > renderer->width && renderer->width > used) {
            size_t part = fitWidth(text + place, end - place, renderer->width - used);
            if (part == end - place) break;
            addPart(row, words, place, place + part);
            place += part;
            row = addRow(renderer->rows);
            addIndent(renderer, row, renderer->listCount);
            used = indentWidth(renderer);
            width = widthOf(text + place, end - place);
        }
        addPart(row, words, place, end);
        used += width;
        // The blanks after a word only if another one follows in the row.
        size_t following = next;
        while (following < length && text[following] != ' ') following++;
        if (next < length && used + (int)(next - end) + widthOf(text + next, following - next) <= renderer->width) { addPart(row, words, end, next); used += (int)(next - end); isEmpty = 0; }
        else used = renderer->width;
        isEmpty = 0;
        place = next;
    }
    freeRow(words);
}

static X51ScreenStyle styleNow(const Renderer *renderer, int *link) {
    X51ScreenStyle style = plain;
    *link = 0;
    for (int index = 0; index < renderer->styleCount; index++) {
        const X51ScreenStyle *layer = &renderer->styles[index];
        if (layer->ink) style.ink = layer->ink;
        if (layer->paper) style.paper = layer->paper;
        style.marks |= layer->marks;
        if (renderer->links[index]) *link = renderer->links[index];
    }
    return style;
}
static void pushStyle(Renderer *renderer, X51ScreenStyle style, int link) {
    if (renderer->styleCount < MOST_STYLES) { renderer->styles[renderer->styleCount] = style; renderer->links[renderer->styleCount] = link; }
    renderer->styleCount++;
}
static void popStyle(Renderer *renderer) { renderer->styleCount--; }
static void addText(Renderer *renderer, const char *text, int length) {
    int link, count = renderer->styleCount;
    if (count > MOST_STYLES) renderer->styleCount = MOST_STYLES;
    X51ScreenStyle style = styleNow(renderer, &link);
    renderer->styleCount = count;
    addSpan(&renderer->words, text, (size_t)length, style, link);
}

// MARK: - What is in a line

enum TokenKind { TokenText, TokenMarks, TokenCode, TokenLink, TokenImage, TokenBreak, TokenAddress };
typedef struct {
    enum TokenKind kind;
    Line text, address;
    char mark;
    int opens, closes, left, closed, openedCount;       // of marks: how many are left; the styles that end and begin here
    unsigned char opened[16];                           // 1: slanted, 2: bold, 3: struck out; the innermost first
} Token;

static void showInline(Renderer *renderer, Line line);

// The ] for the [ at the start; 0: there is none.
static int findBracket(Line line, char open, char close) {
    int depth = 0;
    for (int index = 0; index < line.length; index++) {
        char character = line.text[index];
        if (character == '\\') index++;
        else if (character == '`') {
            int count = 1, end;
            while (index + count < line.length && line.text[index + count] == '`') count++;
            for (end = index + count; end < line.length; end++) {
                int run = 0;
                while (end + run < line.length && line.text[end + run] == '`') run++;
                if (run == count) break;
                end += run;
            }
            index = end < line.length ? end + count - 1 : index + count - 1;
        } else if (character == open) depth++;
        else if (character == close && --depth == 0) return index;
    }
    return 0;
}

static int isSameName(Line left, Line right) {
    left = trim(left);
    right = trim(right);
    return left.length == right.length && strncasecmp(left.text, right.text, (size_t)left.length) == 0;
}

// After [words]: (address "title"), [name] or nothing at all. How long that is, -1: it is no link.
static int readAddress(const Renderer *renderer, Line rest, Line words, Line *address) {
    if (rest.length && rest.text[0] == '(') {
        int end = findBracket(rest, '(', ')');
        if (!end) return -1;
        Line inside = trim((Line){ rest.text + 1, end - 1 });
        int length = 0;
        if (inside.length && inside.text[0] == '<') { inside = cutStart(inside, 1); while (length < inside.length && inside.text[length] != '>') length++; }
        else while (length < inside.length && inside.text[length] != ' ' && inside.text[length] != '\n') length++;
        *address = (Line){ inside.text, length };
        return end + 1;
    }
    Line name = words;
    int length = 0;
    if (rest.length && rest.text[0] == '[') { length = findBracket(rest, '[', ']'); if (!length) return -1; if (length > 1) name = (Line){ rest.text + 1, length - 1 }; length++; }
    for (int index = 0; index < renderer->nameCount; index++) if (isSameName(renderer->names[index].name, name)) { *address = renderer->names[index].address; return length; }
    return -1;
}

static Token *addToken(Token **tokens, int *count, enum TokenKind kind, Line text) {
    Token *last = *count ? &(*tokens)[*count - 1] : NULL;
    if (kind == TokenText && last && last->kind == TokenText && last->text.text + last->text.length == text.text) { last->text.length += text.length; return last; }
    if (*count % 32 == 0) *tokens = mustHave(realloc(*tokens, (size_t)(*count + 32) * sizeof **tokens));
    last = &(*tokens)[(*count)++];
    memset(last, 0, sizeof *last);
    last->kind = kind;
    last->text = text;
    return last;
}

static int isSpaceAt(Line line, int index) { return index < 0 || index >= line.length || line.text[index] == ' ' || line.text[index] == '\n'; }

// Which marks belong together: each that can end something takes the nearest before it that can begin it.
static void pairMarks(Token *tokens, int count) {
    for (int index = 0; index < count; index++) {
        Token *closer = &tokens[index];
        if (closer->kind != TokenMarks || !closer->closes) continue;
        for (int before = index - 1; closer->left && before >= 0; before--) {
            Token *opener = &tokens[before];
            if (opener->kind != TokenMarks || !opener->opens || !opener->left || opener->mark != closer->mark) continue;
            if ((opener->closes || closer->opens) && (opener->text.length + closer->text.length) % 3 == 0 && (opener->text.length % 3 || closer->text.length % 3)) continue;
            if (closer->mark == '~') { if (opener->left != closer->left) continue; }
            int used = closer->mark == '~' ? closer->left : opener->left > 1 && closer->left > 1 ? 2 : 1;
            if (opener->openedCount == (int)sizeof opener->opened) break;
            opener->opened[opener->openedCount++] = (unsigned char)(closer->mark == '~' ? 3 : used);
            opener->left -= used;
            closer->left -= used;
            closer->closed++;
            for (int between = before + 1; between < index; between++) if (tokens[between].kind == TokenMarks) tokens[between].opens = 0;     // they are inside
            if (opener->left) before++;
        }
        if (closer->closed && closer->left) closer->opens = closer->opens && closer->left > 0;
    }
}

static void showInline(Renderer *renderer, Line line) {
    Token *tokens = NULL;
    int count = 0;
    if (++renderer->depth > 20) { addText(renderer, line.text, line.length); renderer->depth--; return; }
    for (int index = 0; index < line.length;) {
        char character = line.text[index];
        Line rest = cutStart(line, index), address;
        if (character == '\\' && rest.length > 1 && isPunctuation(rest.text[1])) { addToken(&tokens, &count, TokenText, (Line){ rest.text + 1, 1 }); index += 2; continue; }
        if (character == '\\' && rest.length > 1 && rest.text[1] == '\n') { addToken(&tokens, &count, TokenBreak, rest); index += 2; continue; }
        if (character == '\n') {
            int blanks = 0;
            while (blanks < index && line.text[index - 1 - blanks] == ' ') blanks++;
            Token *last = count ? &tokens[count - 1] : NULL;
            if (last && last->kind == TokenText) last->text.length -= blanks < last->text.length ? blanks : last->text.length;
            addToken(&tokens, &count, TokenBreak, rest)->left = blanks < 2;     // left: only a new line in the source
            index++;
            while (index < line.length && line.text[index] == ' ') index++;
            continue;
        }
        if (character == '`') {
            int run = 1, end;
            while (run < rest.length && rest.text[run] == '`') run++;
            for (end = run; end < rest.length; end++) {
                int other = 0;
                while (end + other < rest.length && rest.text[end + other] == '`') other++;
                if (other == run) break;
                end += other;
            }
            if (end >= rest.length) { addToken(&tokens, &count, TokenText, (Line){ rest.text, run }); index += run; continue; }
            Line inside = { rest.text + run, end - run };
            if (inside.length > 2 && inside.text[0] == ' ' && inside.text[inside.length - 1] == ' ' && !isBlankLine(inside)) { inside.text++; inside.length -= 2; }
            addToken(&tokens, &count, TokenCode, inside);
            index += end + run;
            continue;
        }
        if (character == '<') {
            int end = 1, isAddress = 0;
            while (end < rest.length && rest.text[end] != '>' && rest.text[end] != ' ' && rest.text[end] != '<' && rest.text[end] != '\n') { isAddress |= rest.text[end] == ':' || rest.text[end] == '@'; end++; }
            if (end < rest.length && rest.text[end] == '>' && isAddress && isLetter(rest.text[1])) { addToken(&tokens, &count, TokenAddress, (Line){ rest.text + 1, end - 1 }); index += end + 1; continue; }
        }
        int isImage = character == '!' && rest.length > 1 && rest.text[1] == '[';
        if (character == '[' || isImage) {
            Line from = cutStart(rest, isImage);
            int end = findBracket(from, '[', ']');
            Line words = { from.text + 1, end - 1 };
            int length = end ? readAddress(renderer, cutStart(from, end + 1), words, &address) : -1;
            if (length >= 0) { addToken(&tokens, &count, isImage ? TokenImage : TokenLink, words)->address = address; index += isImage + end + 1 + length; continue; }
        }
        if (character == '*' || character == '_' || character == '~') {
            int run = 1;
            while (run < rest.length && rest.text[run] == character) run++;
            int hasBefore = !isSpaceAt(line, index - 1), hasAfter = !isSpaceAt(line, index + run);
            int signBefore = hasBefore && isPunctuation(line.text[index - 1]), signAfter = hasAfter && isPunctuation(line.text[index + run]);
            int opens = hasAfter && (!signAfter || !hasBefore || signBefore), closes = hasBefore && (!signBefore || !hasAfter || signAfter);
            if (character == '~' && run > 2) opens = closes = 0;
            Token *token = addToken(&tokens, &count, TokenMarks, (Line){ rest.text, run });
            token->mark = character;
            token->left = run;
            token->opens = character == '_' ? opens && (!closes || signBefore) : opens;       // not within a word_like_this
            token->closes = character == '_' ? closes && (!opens || signAfter) : closes;
            index += run;
            continue;
        }
        addToken(&tokens, &count, TokenText, (Line){ rest.text, 1 });
        index++;
    }
    pairMarks(tokens, count);
    const X51ScreenStyle linkStyle = { X51_COLOR(0x0A84FF), 0, X51_MARK_UNDERLINED };
    for (int index = 0; index < count; index++) {
        const Token *token = &tokens[index];
        switch (token->kind) {
        case TokenText: addText(renderer, token->text.text, token->text.length); break;
        case TokenBreak: if (token->left) addText(renderer, " ", 1); else { endWords(renderer); renderer->hasMarker = 0; } break;
        case TokenCode:
            pushStyle(renderer, codeStyle, 0);
            addText(renderer, "`", 1);
            for (int place = 0; place < token->text.length; place++) addText(renderer, token->text.text[place] == '\n' ? " " : token->text.text + place, 1);
            addText(renderer, "`", 1);
            popStyle(renderer);
            break;
        case TokenLink:
            pushStyle(renderer, linkStyle, addLink(renderer->rows, token->address.text, (size_t)token->address.length));
            showInline(renderer, token->text);
            popStyle(renderer);
            break;
        case TokenAddress:
            pushStyle(renderer, linkStyle, addLink(renderer->rows, token->text.text, (size_t)token->text.length));
            addText(renderer, token->text.text, token->text.length);
            popStyle(renderer);
            break;
        case TokenImage:
            addText(renderer, "[image: ", 8);
            addText(renderer, token->address.text, token->address.length);
            addText(renderer, "]", 1);
            showInline(renderer, token->text);
            break;
        case TokenMarks:
            for (int closed = 0; closed < token->closed; closed++) popStyle(renderer);
            addText(renderer, token->text.text, token->left);
            for (int opened = token->openedCount - 1; opened >= 0; opened--) pushStyle(renderer, (X51ScreenStyle){ 0, 0, token->opened[opened] == 3 ? X51_MARK_STRUCK : token->opened[opened] == 2 ? X51_MARK_BOLD : X51_MARK_ITALIC }, 0);
            break;
        }
    }
    free(tokens);
    renderer->depth--;
}

// MARK: - Blocks

static void showBlocks(Renderer *renderer, const Line *lines, int count);

static int fenceOf(Line line, char *mark) {       // how many of ` or ~ it begins with; 0: it is no fence
    int indent = indentOf(line), count = 0;
    line = cutStart(line, indent);
    if (indent > 3 || !line.length || (line.text[0] != '`' && line.text[0] != '~')) return 0;
    *mark = line.text[0];
    while (count < line.length && line.text[count] == *mark) count++;
    if (*mark == '`' && memchr(line.text + count, '`', (size_t)(line.length - count))) return 0;
    return count >= 3 ? count : 0;
}

static int headingOf(Line line, Line *words) {
    int indent = indentOf(line), level = 0;
    line = cutStart(line, indent);
    while (level < line.length && line.text[level] == '#') level++;
    if (indent > 3 || !level || level > 6 || (level < line.length && line.text[level] != ' ')) return 0;
    line = trim(cutStart(line, level));
    int end = line.length;
    while (end && line.text[end - 1] == '#') end--;
    if (!end || line.text[end - 1] == ' ') line.length = end;
    *words = trim(line);
    return level;
}

static int isRule(Line line) {
    int count = 0;
    char mark = 0;
    if (indentOf(line) > 3) return 0;
    for (int index = 0; index < line.length; index++) {
        char character = line.text[index];
        if (character == ' ') continue;
        if ((character != '-' && character != '*' && character != '_') || (mark && character != mark)) return 0;
        mark = character;
        count++;
    }
    return count >= 3;
}

typedef struct { char mark; int indent, number; } Item;     // indent: of what belongs to it
static int readItem(Line line, Item *item) {
    int indent = indentOf(line), length = 0;
    Line rest = cutStart(line, indent);
    if (indent > 3 || !rest.length || isRule(line)) return 0;
    item->number = 0;
    if (strchr("-+*", rest.text[0])) length = 1;
    else {
        while (length < rest.length && length < 9 && isDigit(rest.text[length])) item->number = item->number * 10 + rest.text[length++] - '0';
        if (!length || length == rest.length || (rest.text[length] != '.' && rest.text[length] != ')')) return 0;
        length++;
    }
    item->mark = rest.text[length - 1];
    rest = cutStart(rest, length);
    if (rest.length && rest.text[0] != ' ') return 0;
    int blanks = indentOf(rest);
    item->indent = indent + length + (blanks > 4 || isBlankLine(rest) ? 1 : blanks);
    return 1;
}

static int isQuote(Line line) { int indent = indentOf(line); return indent < 4 && indent < line.length && line.text[indent] == '>'; }

// HTML stays as it is, line by line, up to an empty line; a comment up to its end.
static int isHtml(Line line) {
    static const char names[] = " address article aside base blockquote body br caption center col colgroup dd details dialog dir div dl dt fieldset figcaption figure footer form frame h1 h2 h3 h4 h5 h6 head header hr html iframe legend li link main menu nav ol option p param pre script section source style summary table tbody td tfoot th thead title tr track ul ";
    int indent = indentOf(line), length = 1;
    line = cutStart(line, indent);
    if (indent > 3 || line.length < 2 || line.text[0] != '<') return 0;
    if (line.length > 3 && strncmp(line.text, "<!--", 4) == 0) return 2;
    if (line.text[1] == '/') length = 2;
    char wanted[20] = " ";
    int count = 1;
    while (length < line.length && (isLetter(line.text[length]) || isDigit(line.text[length])) && count < 17) wanted[count++] = (char)(isLetter(line.text[length]) ? line.text[length] | 32 : line.text[length]), length++;
    wanted[count] = ' ';
    wanted[count + 1] = 0;
    return count > 1 && (length == line.length || strchr(" />", line.text[length])) && strstr(names, wanted) != NULL;
}
// A tag alone in its line is such a block too, but does not end a paragraph.
static int isTagLine(Line line) {
    line = trim(line);
    if (line.length < 3 || line.text[0] != '<' || !(isLetter(line.text[1]) || line.text[1] == '/') || line.text[line.length - 1] != '>') return 0;
    for (int index = 1; index < line.length - 1; index++) if (line.text[index] == '>' || line.text[index] == '<' || (line.text[index] == ':' && !memchr(line.text, ' ', (size_t)index))) return 0;
    return 1;
}

// Whether a line ends the paragraph before it.
static int interrupts(Line line) {
    char mark;
    Line words;
    Item item;
    if (isBlankLine(line) || fenceOf(line, &mark) || headingOf(line, &words) || isRule(line) || isQuote(line) || isHtml(line)) return 1;
    return readItem(line, &item) && !isBlankLine(cutStart(line, item.indent)) && (strchr("-+*", item.mark) || item.number == 1);
}

static void showParagraph(Renderer *renderer, const Line *lines, int count) {
    X51Text text = { 0 };
    endWords(renderer);
    if (!renderer->hasMarker) addGap(renderer);
    for (int index = 0; index < count; index++) {
        Line line = cutStart(lines[index], indentOf(lines[index]));
        if (index) x51AddText(&text, "\n");
        x51AddBytes(&text, line.text, (size_t)line.length);
    }
    while (text.length && text.bytes[text.length - 1] == ' ') text.bytes[--text.length] = 0;
    showInline(renderer, (Line){ x51TextOf(&text), (int)text.length });
    endWords(renderer);
    x51FreeText(&text);
    if (!renderer->isTight) renderer->needsGap = 1;
}

static void showHeading(Renderer *renderer, Line words, int level) {
    static const X51ScreenStyle styles[] = { { X51_COLOR(0xFFFFFF), X51_COLOR(0x800080), X51_MARK_BOLD }, { X51_PALETTE(6), 0, X51_MARK_BOLD }, { X51_PALETTE(3), 0, X51_MARK_BOLD }, { X51_COLOR(0xFFFFFF), 0, X51_MARK_BOLD } };
    X51ScreenStyle style = styles[level > 4 ? 3 : level - 1];
    endWords(renderer);
    addGap(renderer);
    pushStyle(renderer, style, 0);
    if (level == 1) { Row *row = &renderer->words; addWords(row, "\xC2\xA0", style); }      // that is not broken at
    showInline(renderer, words);
    if (level == 1) addWords(&renderer->words, "\xC2\xA0", style);
    endWords(renderer);
    popStyle(renderer);
    if (level == 2) {
        Row *row = addRow(renderer->rows);
        addIndent(renderer, row, renderer->listCount);
        int width = renderer->width - indentWidth(renderer);
        for (int index = 0; index < (width > 60 ? 60 : width < 1 ? 1 : width); index++) addWords(row, "─", (X51ScreenStyle){ X51_PALETTE(6), 0, 0 });
    }
    renderer->needsGap = 1;
}

static int isWord(Line line, const char *word) { return line.length == (int)strlen(word) && strncasecmp(line.text, word, (size_t)line.length) == 0; }

static void showCode(Renderer *renderer, const Line *lines, int count, int indent, Line language) {
    X51Text code = { 0 };
    Rows rows = { NULL, 0, NULL, 0 };
    char name[32];
    endWords(renderer);
    addGap(renderer);
    for (int length = 0; length <= language.length; length++) if (length == language.length || language.text[length] == ' ') { language.length = length; break; }
    if (isWord(language, "markdown") || isWord(language, "md")) {   // it shows Markdown, so that is shown
        showBlocks(renderer, lines, count);
        renderer->needsGap = 1;
        return;
    }
    for (int index = 0; index < count; index++) {
        int before = indentOf(lines[index]);
        Line line = cutStart(lines[index], before < indent ? before : indent);
        x51AddBytes(&code, line.text, (size_t)line.length);
        x51AddText(&code, "\n");
    }
    if (language.length) {
        Row *row = addRow(renderer->rows);
        addMarkerRow(renderer, row);
        addWords(row, "▎", quiet);
        addSpan(row, language.text, (size_t)language.length, quiet, 0);
    }
    snprintf(name, sizeof name, "%.*s", language.length, language.text);
    if (!addCode(&rows, x51TextOf(&code), name)) for (const char *place = x51TextOf(&code); *place;) {
        size_t length = strcspn(place, "\n");
        addSpan(addRow(&rows), place, length, (X51ScreenStyle){ X51_PALETTE(2), 0, 0 }, 0);
        place += length + 1;
    }
    int inside = renderer->width - indentWidth(renderer) - 2;
    for (int index = 0; index < rows.count; index++) {
        Rows pieces = { NULL, 0, NULL, 0 };
        addRowsOf(&pieces, &rows.rows[index], inside > 0 ? inside : 1, "");
        for (int piece = 0; piece < pieces.count; piece++) {
            Row *row = addRow(renderer->rows);
            addMarkerRow(renderer, row);
            addWords(row, "▎ ", quiet);
            addPart(row, &pieces.rows[piece], 0, pieces.rows[piece].text.length);
        }
        freeRows(&pieces);
    }
    freeRows(&rows);
    x51FreeText(&code);
    renderer->needsGap = 1;
}

// MARK: Tables

static int readCells(Line line, Line cells[], int limit) {
    int count = 0, start = 0;
    line = trim(line);
    if (line.length && line.text[0] == '|') line = cutStart(line, 1);
    for (int index = 0; index <= line.length; index++) {
        if (index < line.length && line.text[index] == '\\') { index++; continue; }
        if (index < line.length && line.text[index] != '|') continue;
        if (index == line.length && start == index && count) break;        // after the last |
        if (count < limit) cells[count++] = trim((Line){ line.text + start, index - start });
        start = index + 1;
    }
    return count;
}

#define MOST_COLUMNS 32
static int isTable(const Line *lines, int count) {
    Line cells[MOST_COLUMNS], rule[MOST_COLUMNS];
    if (count < 2 || !memchr(lines[0].text, '|', (size_t)lines[0].length) || !memchr(lines[1].text, '-', (size_t)lines[1].length)) return 0;
    int ruleCount = readCells(lines[1], rule, MOST_COLUMNS);
    if (readCells(lines[0], cells, MOST_COLUMNS) != ruleCount) return 0;
    for (int index = 0; index < ruleCount; index++) {
        Line cell = rule[index];
        if (cell.length && cell.text[0] == ':') cell = cutStart(cell, 1);
        if (cell.length && cell.text[cell.length - 1] == ':') cell.length--;
        if (!cell.length) return 0;
        for (int place = 0; place < cell.length; place++) if (cell.text[place] != '-') return 0;
    }
    return ruleCount;
}

static void addTableRule(Renderer *renderer, const int *widths, int columns, const char *left, const char *middle, const char *right) {
    Row *row = addRow(renderer->rows);
    addIndent(renderer, row, renderer->listCount);
    addWords(row, left, quiet);
    for (int column = 0; column < columns; column++) {
        for (int index = 0; index < widths[column] + 2; index++) addWords(row, "─", quiet);
        addWords(row, column == columns - 1 ? right : middle, quiet);
    }
}

static int showTable(Renderer *renderer, const Line *lines, int count, int columns) {     // how many lines it has
    int widths[MOST_COLUMNS] = { 0 }, rowCount = 0;
    Row *cells = NULL;
    endWords(renderer);
    addGap(renderer);
    renderer->hasMarker = 0;
    int end = 0;
    for (; end < count && (end < 2 || !interrupts(lines[end])); end++) {
        Line parts[MOST_COLUMNS];
        if (end == 1) continue;
        int partCount = readCells(lines[end], parts, MOST_COLUMNS);
        cells = mustHave(realloc(cells, (size_t)((rowCount + 1) * columns) * sizeof *cells));
        for (int column = 0; column < columns; column++) {
            Row *cell = &cells[rowCount * columns + column];
            if (!rowCount) pushStyle(renderer, (X51ScreenStyle){ 0, 0, X51_MARK_BOLD }, 0);
            if (column < partCount) {
                X51Text words = { 0 };
                for (int index = 0; index < parts[column].length; index++) if (parts[column].text[index] != '\\' || index + 1 == parts[column].length || parts[column].text[index + 1] != '|') x51AddBytes(&words, parts[column].text + index, 1);
                showInline(renderer, (Line){ x51TextOf(&words), (int)words.length });
                x51FreeText(&words);
            }
            if (!rowCount) popStyle(renderer);
            *cell = renderer->words;
            memset(&renderer->words, 0, sizeof renderer->words);
            int width = widthOf(x51TextOf(&cell->text), cell->text.length);
            if (width > widths[column]) widths[column] = width;
        }
        rowCount++;
    }
    addTableRule(renderer, widths, columns, "┌", "┬", "┐");
    for (int number = 0; number < rowCount; number++) {
        Row *row = addRow(renderer->rows);
        addIndent(renderer, row, renderer->listCount);
        addWords(row, "│", quiet);
        for (int column = 0; column < columns; column++) {
            Row *cell = &cells[number * columns + column];
            addWords(row, " ", plain);
            addPart(row, cell, 0, cell->text.length);
            for (int used = widthOf(x51TextOf(&cell->text), cell->text.length); used <= widths[column]; used++) addWords(row, " ", plain);
            addWords(row, "│", quiet);
            freeRow(cell);
        }
        if (!number && rowCount > 1) addTableRule(renderer, widths, columns, "├", "┼", "┤");
    }
    addTableRule(renderer, widths, columns, "└", "┴", "┘");
    free(cells);
    renderer->needsGap = 1;
    return end;
}

// MARK: Lists and quotes

static int showList(Renderer *renderer, const Line *lines, int count, Item first) {
    Line *inside = mustHave(malloc((size_t)count * sizeof *inside));
    const int wasTight = renderer->isTight;
    int at = 0, isLoose = 0;
    // A list with an empty line between what is in it has them between its paragraphs too.
    for (int pass = 0; pass < 2; pass++) {
        Item item = first;
        at = 0;
        if (pass) {
            endWords(renderer);
            if (!renderer->listCount) addGap(renderer);
            if (renderer->listCount < MOST_LISTS) renderer->lists[renderer->listCount] = (List){ item.number || isDigit(trim(lines[0]).text[0]), item.number };
            renderer->listCount++;
        }
        for (;;) {
            int insideCount = 0, end = at, blankCount = 0, isOpen = 1;     // isOpen: a paragraph can go on without the indent
            char fence = 0;
            for (; end < count; end++) {
                Line line = lines[end];
                char mark;
                Item other;
                if (end == at) line = cutStart(line, item.indent);
                else if (isBlankLine(line)) { blankCount++; inside[insideCount++] = (Line){ line.text, 0 }; isOpen = 0; if (insideCount == 1 + blankCount && isBlankLine(inside[0]) && blankCount > 0) { end++; break; } continue; }
                else if (indentOf(line) >= item.indent) { if (blankCount && !fence) isLoose |= 1; line = cutStart(line, item.indent); }
                else if (!isOpen || fence || interrupts(line) || readItem(line, &other)) break;
                if (fenceOf(line, &mark)) fence = fence ? 0 : mark;
                inside[insideCount++] = line;
                blankCount = 0;
                isOpen = !isBlankLine(line) && !fence;
            }
            while (insideCount && isBlankLine(inside[insideCount - 1])) insideCount--;
            if (pass) {
                List *list = &renderer->lists[renderer->listCount <= MOST_LISTS ? renderer->listCount - 1 : MOST_LISTS - 1];
                if (list->isNumbered) snprintf(renderer->marker, sizeof renderer->marker, "%d. ", list->next++); else strcpy(renderer->marker, "• ");
                renderer->hasMarker = 1;
                renderer->isTight = !isLoose;
                showBlocks(renderer, inside, insideCount);
                endWords(renderer);
                if (renderer->hasMarker) { Row *row = addRow(renderer->rows); addMarkerRow(renderer, row); }
                renderer->needsGap = 0;
            }
            Item next;
            int isNext = end < count && readItem(lines[end], &next) && next.mark == item.mark;
            if (isNext && blankCount) isLoose = 1;
            at = end;
            if (!isNext) break;
            item = next;
        }
    }
    free(inside);
    renderer->isTight = wasTight;
    if (!--renderer->listCount) renderer->needsGap = 1;
    return at;
}

static int showQuote(Renderer *renderer, const Line *lines, int count) {
    Line *inside = mustHave(malloc((size_t)count * sizeof *inside));
    const int wasTight = renderer->isTight;
    int end = 0;
    for (; end < count; end++) {
        Line line = lines[end];
        if (isQuote(line)) { line = cutStart(line, indentOf(line) + 1); if (line.length && line.text[0] == ' ') line = cutStart(line, 1); }
        else if (interrupts(line) || isBlankLine(inside[end - 1])) break;
        inside[end] = line;
    }
    endWords(renderer);
    if (!renderer->hasMarker) addGap(renderer);
    renderer->quoteCount++;
    renderer->isTight = 0;
    pushStyle(renderer, (X51ScreenStyle){ 0, 0, X51_MARK_ITALIC }, 0);
    showBlocks(renderer, inside, end);
    endWords(renderer);
    popStyle(renderer);
    renderer->quoteCount--;
    renderer->isTight = wasTight;
    renderer->needsGap = 1;
    free(inside);
    return end;
}

static void showBlocks(Renderer *renderer, const Line *lines, int count) {
    if (++renderer->depth > 20) { if (count) showParagraph(renderer, lines, count); renderer->depth--; return; }
    for (int at = 0; at < count;) {
        Line line = lines[at], words;
        char mark;
        Item item;
        int length, end = at + 1;
        if (isBlankLine(line)) { at++; continue; }
        if (indentOf(line) > 3) {
            while (end < count && (isBlankLine(lines[end]) || indentOf(lines[end]) > 3)) end++;
            int last = end;
            while (isBlankLine(lines[last - 1])) last--;
            showCode(renderer, lines + at, last - at, 4, (Line){ "", 0 });
        } else if ((length = fenceOf(line, &mark))) {
            for (char other; end < count; end++) { int closing = fenceOf(lines[end], &other); if (closing >= length && other == mark && trim(lines[end]).length == closing) break; }
            showCode(renderer, lines + at + 1, end - at - 1, indentOf(line), trim(cutStart(line, indentOf(line) + length)));
            if (end < count) end++;
        } else if ((length = headingOf(line, &words))) showHeading(renderer, words, length);
        else if (isRule(line)) {
            endWords(renderer);
            addGap(renderer);
            Row *row = addRow(renderer->rows);
            for (int index = 0; index < 40 && index < renderer->width; index++) addWords(row, "─", quiet);
            renderer->needsGap = 1;
        } else if ((length = isHtml(line)) || isTagLine(line)) {
            endWords(renderer);
            addGap(renderer);
            for (end = at; end < count; end++) {
                Row words = { { 0 }, NULL, 0, 0 };
                int isLast = 0;
                if (length != 2 && isBlankLine(lines[end])) break;
                for (int place = 0; place + 3 <= lines[end].length; place++) isLast |= strncmp(lines[end].text + place, "-->", 3) == 0;
                addIndent(renderer, &words, renderer->listCount);
                addSpan(&words, lines[end].text, (size_t)lines[end].length, plain, 0);
                addRowsOf(renderer->rows, &words, renderer->width, "");
                freeRow(&words);
                if (length == 2 && isLast) { end++; break; }
            }
            renderer->hasMarker = 0;
            renderer->needsGap = 1;
        } else if (isQuote(line)) end = at + showQuote(renderer, lines + at, count - at);
        else if (readItem(line, &item)) end = at + showList(renderer, lines + at, count - at, item);
        else if ((length = isTable(lines + at, count - at))) end = at + showTable(renderer, lines + at, count - at, length);
        else {
            int level = 0;
            for (; end < count; end++) {
                Line under = trim(lines[end]);
                int same = 0;
                while (same < under.length && under.text[same] == under.text[0]) same++;
                if (under.length && same == under.length && indentOf(lines[end]) < 4 && (under.text[0] == '=' || under.text[0] == '-')) { level = under.text[0] == '=' ? 1 : 2; break; }
                if (interrupts(lines[end]) || isTable(lines + end, count - end)) break;
            }
            if (level) {
                X51Text all = { 0 };
                for (int index = at; index < end; index++) { Line one = trim(lines[index]); x51AddFormat(&all, "%s%.*s", index > at ? " " : "", one.length, one.text); }
                showHeading(renderer, (Line){ x51TextOf(&all), (int)all.length }, level);
                x51FreeText(&all);
                end++;
            } else showParagraph(renderer, lines + at, end - at);
        }
        at = end;
    }
    renderer->depth--;
}

// Whole answers sometimes come within ```markdown.
static const char *withoutFence(const char *text, size_t *length) {
    while (*length && strchr(" \n", *text)) { text++; --*length; }
    while (*length && strchr(" \n", text[*length - 1])) --*length;
    size_t start = strncmp(text, "```markdown\n", 12) == 0 ? 12 : strncmp(text, "```md\n", 6) == 0 ? 6 : 0;
    if (!start || *length < start + 3 || strncmp(text + *length - 3, "```", 3) != 0) return text;
    *length -= start + 3;
    return text + start;
}

void addMarkdown(Rows *rows, const char *text, int width) {
    Renderer *renderer = mustHave(calloc(1, sizeof *renderer));
    Line *lines = NULL;
    int count = 0, isCode = 0;
    X51Text source = { 0 };
    for (int column = 0; *text; text++) {         // tabs are as wide as in code
        if (*text == '\t') do x51AddText(&source, " "); while (++column % 4);
        else if (*text != '\r') { x51AddBytes(&source, text, 1); column = *text == '\n' ? 0 : column + ((*text & 0xC0) != 0x80); }
    }
    size_t length = source.length;
    const char *place = x51TextOf(&source), *end;
    const char *whole = withoutFence(place, &length);
    if (whole == place || !length) { place = x51TextOf(&source); if (!length) { x51FreeText(&source); free(renderer); return; } }
    place = whole;
    end = place + length;
    renderer->rows = rows;
    renderer->width = width > 0 ? width : 1;
    while (place < end) {
        const char *stop = memchr(place, '\n', (size_t)(end - place));
        Line line = { place, (int)((stop ? stop : end) - place) };
        char mark;
        place += line.length + 1;
        if (fenceOf(line, &mark)) isCode = !isCode;
        // [name]: address
        Line start = trim(line);
        int close = start.length && start.text[0] == '[' && !isCode && indentOf(line) < 4 ? findBracket(start, '[', ']') : 0;
        if (close > 1 && close + 2 < start.length && start.text[close + 1] == ':' && renderer->nameCount < MOST_NAMES) {
            Line address = trim(cutStart(start, close + 2));
            for (int index = 0; index < address.length; index++) if (address.text[index] == ' ') address.length = index;
            if (address.length > 2 && address.text[0] == '<') { address.text++; address.length -= 2; }
            renderer->names[renderer->nameCount].name = (Line){ start.text + 1, close - 1 };
            renderer->names[renderer->nameCount++].address = address;
            continue;
        }
        if (count % 64 == 0) lines = mustHave(realloc(lines, (size_t)(count + 64) * sizeof *lines));
        lines[count++] = line;
    }
    showBlocks(renderer, lines, count);
    endWords(renderer);
    freeRow(&renderer->words);
    while (rows->count && !rows->rows[rows->count - 1].text.length) freeRow(&rows->rows[--rows->count]);
    free(lines);
    free(renderer);
    x51FreeText(&source);
}
