// The tool web_fetch: what is at a web address, as text.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Agent.h"
#include "X51Http.h"
#include "X51Screen.h"
#include "X51Secure.h"

#define MOST_BYTES (2u << 20)
#define MOST_REDIRECTS 10
#define FETCH_MILLISECONDS 30000
typedef struct { X51Text body; char kind[128], target[2048]; int isCut, isLate; uint32_t end; } Page;      // end: when it has taken too long

static void takeHeader(void *context, const char *name, const char *value) {
    Page *page = context;
    if (strcasecmp(name, "Content-Type") == 0) strlcpy(page->kind, value, sizeof page->kind);
    if (strcasecmp(name, "Location") == 0) strlcpy(page->target, value, sizeof page->target);
}
static int takeBody(void *context, const char *bytes, size_t count) {
    Page *page = context;
    size_t room = MOST_BYTES - page->body.length;
    if (count > room) { count = room; page->isCut = 1; }
    x51AddBytes(&page->body, bytes, count);
    if ((int)(page->end - x51Milliseconds()) <= 0) page->isLate = 1;
    return page->isCut || page->isLate || tend();
}

// Where a redirection leads, from the address that gave it.
static void resolve(const char *base, const char *target, char *address, size_t capacity) {
    const char *host = strstr(base, "://"), *path = host ? strchr(host + 3, '/') : NULL;
    int start = (int)(path ? path - base : (ptrdiff_t)strlen(base)), folder = start;
    if (strstr(target, "://")) { strlcpy(address, target, capacity); return; }
    if (strncmp(target, "//", 2) == 0) { snprintf(address, capacity, "%.*s:%s", (int)strcspn(base, ":"), base, target); return; }
    for (const char *place = path; place && *place && *place != '?' && *place != '#'; place++) if (*place == '/') folder = (int)(place - base);
    if (*target == '/') snprintf(address, capacity, "%.*s%s", start, base, target);
    else snprintf(address, capacity, "%.*s/%s", folder, base, target);
}

static const char *skipElement(const char *place, const char *name) {      // to after </name>
    size_t length = strlen(name);
    for (; *place; place++) if (place[0] == '<' && place[1] == '/' && strncasecmp(place + 2, name, length) == 0) { place += strcspn(place, ">"); return *place ? place + 1 : place; }
    return place;
}

static void addSign(X51Text *text, const char **place) {       // &...;
    static const struct { const char *name, *sign; } signs[] = { { "nbsp", " " }, { "lt", "<" }, { "gt", ">" }, { "quot", "\"" }, { "apos", "'" }, { "amp", "&" } };
    const char *name = *place + 1;
    size_t length = strcspn(name, "; \n<&");
    if (name[length] == ';' && *name == '#') {
        char *end, bytes[5];
        int isHex = (name[1] | 32) == 'x';
        unsigned long letter = strtoul(name + 1 + isHex, &end, isHex ? 16 : 10);
        if (end == name + length && letter && letter < 0x110000 && (letter < 0xD800 || letter > 0xDFFF)) { x51AddBytes(text, bytes, (size_t)x51WriteLetter((uint32_t)letter, bytes)); *place = name + length + 1; return; }
    }
    for (size_t index = 0; name[length] == ';' && index < sizeof signs / sizeof signs[0]; index++) {
        if (strlen(signs[index].name) != length || strncmp(name, signs[index].name, length) != 0) continue;
        x51AddText(text, signs[index].sign);
        *place = name + length + 1;
        return;
    }
    x51AddText(text, "&");
    *place = name;
}

static int isBlock(const char *tag) {
    static const char *const names[] = { "p", "div", "br", "li", "tr", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "table", "section", "article", "header", "footer", "pre", "blockquote" };
    size_t length = 0;
    if (*tag == '/') tag++;
    while (isalnum((unsigned char)tag[length])) length++;
    for (size_t index = 0; index < sizeof names / sizeof names[0]; index++) if (strlen(names[index]) == length && strncasecmp(tag, names[index], length) == 0) return 1;
    return 0;
}

static void readHtml(const char *place, X51Text *text) {
    X51Text raw = { 0 };
    while (*place) {
        if (strncmp(place, "<!--", 4) == 0) { const char *end = strstr(place + 4, "-->"); place = end ? end + 3 : place + strlen(place); }
        else if (strncasecmp(place, "<script", 7) == 0) place = skipElement(place, "script");
        else if (strncasecmp(place, "<style", 6) == 0) place = skipElement(place, "style");
        else if (*place == '<' && (isalpha((unsigned char)place[1]) || strchr("/!?", place[1]))) { if (isBlock(place + 1)) x51AddText(&raw, "\n"); place += strcspn(place, ">"); place += *place != 0; }
        else if (*place == '&') addSign(&raw, &place);
        else if (strncmp(place, "\xC2\xA0", 2) == 0) { x51AddText(&raw, " "); place += 2; }
        else x51AddBytes(&raw, place++, 1);
    }
    // Blanks and empty lines, never more than one.
    int isEmptyBefore = 1;
    for (const char *line = x51TextOf(&raw); *line;) {
        const char *end = line + strcspn(line, "\n");
        size_t before = text->length;
        for (int hasBlank = 0; line < end; line++) {
            if (strchr(" \t\r", *line)) { hasBlank = text->length > before; continue; }
            if (hasBlank) x51AddText(text, " ");
            hasBlank = 0;
            x51AddBytes(text, line, 1);
        }
        if (text->length > before || !isEmptyBefore) x51AddText(text, "\n");
        isEmptyBefore = text->length == before || (text->length == before + 1 && text->bytes[before] == '\n');
        line += *line == '\n';
    }
    while (text->length && text->bytes[text->length - 1] == '\n') text->bytes[--text->length] = 0;
    x51FreeText(&raw);
}

int fetchTool(const X51Json *input, X51Text *output) {
    static const char *const kinds[] = { "text/", "json", "xml", "javascript", "yaml", "x-sh", "markdown" };
    const char *wanted = x51JsonTextOf(input, "url");
    int limit = (int)x51JsonNumberOf(input, "max_chars", 30000), status = 0, isGood = 0;
    char address[2048], next[2048];
    Page page = { 0 };
    if (!wanted) return missing(output, "url");
    wanted += strspn(wanted, " \t\n");
    if (strncasecmp(wanted, "http://", 7) != 0 && strncasecmp(wanted, "https://", 8) != 0) {
        size_t length = strspn(wanted, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+-.");
        x51AddFormat(output, "invalid input: only http and https URLs are supported, not \"%.*s\"", wanted[length] == ':' ? (int)length : 0, wanted);
        return 1;
    }
    if (strlcpy(address, wanted, sizeof address) >= sizeof address) { x51AddText(output, "invalid input: the url is too long"); return 1; }
    address[strcspn(address, " \t\r\n")] = 0;
    limit = limit < 1 ? 1 : limit > 100000 ? 100000 : limit;
    page.end = x51Milliseconds() + FETCH_MILLISECONDS;      // for all of it, however many places it leads to
    for (int count = 0;; count++) {
        int remaining = (int)(page.end - x51Milliseconds());
        X51HttpRequest request = { .address = address, .headers = "User-Agent: agentiloop\r\n", .patience = remaining, .context = &page, .headerReceived = takeHeader, .bodyReceived = takeBody };
        x51ClearText(&page.body);
        page.kind[0] = page.target[0] = 0;
        page.isCut = 0;
        status = remaining > 0 ? x51RequestHttp(&request) : -X51ErrorTimedOut;
        if (page.isLate) status = -X51ErrorTimedOut;
        if (status < 300 || status > 399 || status == 304 || !page.target[0] || count == MOST_REDIRECTS) break;
        resolve(address, page.target, next, sizeof next);
        if (strncasecmp(address, "https:", 6) == 0 && strncasecmp(next, "https:", 6) != 0) { x51AddFormat(output, "%s leads to %s, which is not secure", address, next); x51FreeText(&page.body); return 1; }
        strlcpy(address, next, sizeof address);
    }
    int isText = !page.kind[0];
    for (char *place = page.kind; *place; place++) *place = (char)tolower((unsigned char)*place);
    for (size_t index = 0; index < sizeof kinds / sizeof kinds[0]; index++) isText |= strstr(page.kind, kinds[index]) != NULL;
    if (status < 0) x51AddFormat(output, "request failed: %s", status == -X51ErrorNotFound ? "there is no such computer" : status == -X51ErrorNotSecure ? x51SecureProblem() : strerror(-status));
    else if (status < 200 || status > 299) x51AddFormat(output, "HTTP %d for %s", status, address);
    else if (!isText) x51AddFormat(output, "unsupported content type %s; web_fetch only reads text", page.kind);
    else {
        X51Text text = { 0 };
        for (size_t index = 0; index < page.body.length; index++) if (!page.body.bytes[index]) page.body.bytes[index] = ' ';
        const char *body = x51TextOf(&page.body), *start = body + strspn(body, " \t\r\n");
        if (strstr(page.kind, "html") || (!page.kind[0] && strncasecmp(start, "<!doctype html", 14) == 0)) readHtml(body, &text); else x51AddText(&text, body);
        const char *place = x51TextOf(&text), *whole = place;
        for (int count = 0; *place && count < limit; count++) x51ReadLetter(&place);
        x51AddFormat(output, "%s (%d)\n\n", address, status);
        x51AddBytes(output, whole, (size_t)(place - whole));
        if (*place || page.isCut) x51AddFormat(output, "\n…[truncated at %d characters]", limit);
        x51FreeText(&text);
        isGood = 1;
    }
    x51FreeText(&page.body);
    return !isGood;
}
