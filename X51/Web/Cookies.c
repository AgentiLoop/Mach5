// Cookies (RFC 6265): what servers have a browser remember and say again. Only the site whose page
// is shown gets and gives any; those of others in the page do not (that is up to the caller).
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Web.h"

#define LONGEST_COOKIE 4096
#define SITE_LIMIT 60               // cookies of one site
#define JAR_LIMIT 1500
#define LONGEST_LIFE (400u * 86400)
#define SESSION_LIFE 86400u         // of those without an end: they are for one sitting, which windows that come back go on with

// MARK: - Sites

typedef struct { char host[256]; char path[2300]; int isSecure; } Place;

static int readPlace(const char *address, Place *place) {
    if (strncmp(address, "https://", 8) == 0) { place->isSecure = 1; address += 8; }
    else if (strncmp(address, "http://", 7) == 0) { place->isSecure = 0; address += 7; }
    else return 0;
    size_t length = strcspn(address, ":/?#");
    if (!length || length >= sizeof place->host) return 0;
    for (size_t index = 0; index < length; index++) place->host[index] = (char)tolower((unsigned char)address[index]);
    place->host[length] = 0;
    address += length;
    address += strcspn(address, "/?#");
    length = strcspn(address, "?#");
    if (length + 2 > sizeof place->path) return 0;
    if (*address != '/') strcpy(place->path, "/"); else { memcpy(place->path, address, length); place->path[length] = 0; }
    return 1;
}

static int isNumbers(const char *host) { return host[strspn(host, "0123456789.")] == 0 || strchr(host, ':') != NULL; }

// Whether anybody can have a name below this one, as below "com" or "co.uk". A guess with the usual ones.
static int isShared(const char *domain) {
    static const char hosts[] = "github.io gitlab.io pages.dev workers.dev vercel.app netlify.app herokuapp.com appspot.com web.app firebaseapp.com blogspot.com cloudfront.net "
        "amazonaws.com azurewebsites.net fly.dev onrender.com surge.sh glitch.me repl.co";
    const char *dot = strchr(domain, '.');
    if (!dot) return 1;
    if (isAmong(domain, hosts)) return 1;
    if (strchr(dot + 1, '.') || strlen(dot + 1) != 2) return 0;
    char first[16];
    size_t length = (size_t)(dot - domain);
    if (length >= sizeof first) return 0;
    memcpy(first, domain, length);
    first[length] = 0;
    return isAmong(first, "co com org net ac gov edu mil or ne go gob nom sch ltd plc me id web info");
}

// The part of a host's name that somebody has to himself.
static const char *siteOf(const char *host) {
    const char *site = host;
    if (isNumbers(host)) return host;
    for (const char *next = host; next; ) {
        if (isShared(next)) break;
        site = next;
        next = strchr(next, '.');
        if (next) next++;
    }
    return site;
}

int isSameSite(const char *address, const char *other) {
    Place one, two;
    return readPlace(address, &one) && readPlace(other, &two) && one.isSecure == two.isSecure && strcmp(siteOf(one.host), siteOf(two.host)) == 0;
}

// MARK: - The jar

static void freeCookie(Cookie *cookie) { free(cookie->domain); free(cookie->path); free(cookie->name); free(cookie->value); free(cookie); }

void freeJar(Jar *jar) {
    for (Cookie *cookie = jar->first, *next; cookie; cookie = next) { next = cookie->next; freeCookie(cookie); }
    jar->first = NULL;
}

static char *copyOf(const char *text, size_t length) {
    Buffer copy = { 0 };
    addToBuffer(&copy, text, length);
    return copy.bytes;
}

// In place of one with the same name for the same place.
static void putCookie(Jar *jar, Cookie *added) {
    int siteCount = 0, count = 0;
    for (Cookie **place = &jar->first, *cookie; (cookie = *place);) {
        if (strcmp(cookie->domain, added->domain) == 0 && strcmp(cookie->path, added->path) == 0 && strcmp(cookie->name, added->name) == 0) {
            added->created = cookie->created;
            *place = cookie->next;
            freeCookie(cookie);
            continue;
        }
        count++;
        siteCount += strcmp(siteOf(cookie->domain), siteOf(added->domain)) == 0;
        place = &cookie->next;
    }
    if (siteCount >= SITE_LIMIT || count >= JAR_LIMIT) { // the oldest goes
        Cookie **oldest = NULL;
        for (Cookie **place = &jar->first; *place; place = &(*place)->next)
            if ((siteCount < SITE_LIMIT || strcmp(siteOf((*place)->domain), siteOf(added->domain)) == 0) && (!oldest || (*place)->created < (*oldest)->created)) oldest = place;
        if (oldest) { Cookie *gone = *oldest; *oldest = gone->next; freeCookie(gone); }
    }
    added->next = jar->first;
    jar->first = added;
}

static void dropCookie(Jar *jar, const Cookie *wanted) {
    for (Cookie **place = &jar->first, *cookie; (cookie = *place);) {
        if (strcmp(cookie->domain, wanted->domain) || strcmp(cookie->path, wanted->path) || strcmp(cookie->name, wanted->name)) { place = &cookie->next; continue; }
        *place = cookie->next;
        freeCookie(cookie);
    }
}

// MARK: - What servers say

// "Wed, 21 Oct 2026 07:28:00 GMT" and its older forms; 0: it is no time.
static uint32_t readTime(const char *text, uint32_t otherwise) {
    int day = 0, month = 0, year = -1, hour = -1, minute = 0, second = 0;
    while (*text) {
        static const char months[] = "janfebmaraprmayjunjulaugsepoctnovdec";
        while (*text && !isalnum((unsigned char)*text)) text++;
        const char *word = text;
        while (isalnum((unsigned char)*text) || *text == ':') text++;
        size_t length = (size_t)(text - word);
        if (!length) break;
        if (memchr(word, ':', length)) {
            char *end;
            hour = (int)strtol(word, &end, 10);
            if (*end == ':') minute = (int)strtol(end + 1, &end, 10);
            if (*end == ':') second = (int)strtol(end + 1, &end, 10);
        } else if (isdigit((unsigned char)*word)) {
            int number = atoi(word);
            if (!day && length <= 2) day = number; else if (year < 0) year = number;
        } else if (length >= 3 && !month) {
            for (int index = 0; index < 12; index++) if (tolower((unsigned char)word[0]) == months[index * 3] && tolower((unsigned char)word[1]) == months[index * 3 + 1] && tolower((unsigned char)word[2]) == months[index * 3 + 2]) month = index + 1;
        }
    }
    if (year >= 0 && year < 70) year += 2000; else if (year >= 70 && year < 100) year += 1900;
    if (day < 1 || day > 31 || !month || year < 1601 || hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0 || second > 60) return otherwise;
    if (year < 1970) return 1;
    if (year > 2100) return 0xFFFFFFFF;
    // Days since 1970, of years that begin in March.
    int from = month <= 2 ? year - 1 : year, shifted = (month + 9) % 12;
    uint32_t days = (uint32_t)(from * 365 + from / 4 - from / 100 + from / 400 + (shifted * 306 + 5) / 10 + day - 1 - 719468);
    return days * 86400 + (uint32_t)(hour * 3600 + minute * 60 + second);
}

static void trim(const char **from, const char **to) {
    while (*from < *to && (**from == ' ' || **from == '\t')) ++*from;
    while (*to > *from && ((*to)[-1] == ' ' || (*to)[-1] == '\t')) --*to;
}

static int isBelow(const char *host, const char *domain) { // or the same
    size_t length = strlen(host), wanted = strlen(domain);
    return strcmp(host, domain) == 0 || (length > wanted && !isNumbers(host) && host[length - wanted - 1] == '.' && strcmp(host + length - wanted, domain) == 0);
}

void takeCookie(Jar *jar, const char *address, const char *line, uint32_t now) {
    Place place;
    const char *end = line + strcspn(line, ";"), *equals = memchr(line, '=', (size_t)(end - line)), *name = line, *nameEnd = equals, *value = equals ? equals + 1 : line, *valueEnd = end;
    char domain[256] = "", path[1024] = "";
    int isStrict = 0, isForAll = 0, isSecure = 0, isHttpOnly = 0, hasAge = 0;
    uint32_t expires = now + SESSION_LIFE;
    if (!equals || !readPlace(address, &place)) return;
    trim(&name, &nameEnd);
    trim(&value, &valueEnd);
    if (name == nameEnd || (size_t)(nameEnd - name) + (size_t)(valueEnd - value) > LONGEST_COOKIE) return;
    for (const char *at = line; *at; at++) if ((unsigned char)*at < ' ' && *at != '\t') return;
    while (*end) {
        const char *from = end + 1, *to = from + strcspn(from, ";"), *middle = memchr(from, '=', (size_t)(to - from)), *keyEnd = middle ? middle : to, *said = middle ? middle + 1 : to, *saidEnd = to;
        char key[16] = "", text[1024];
        end = to;
        trim(&from, &keyEnd);
        trim(&said, &saidEnd);
        if ((size_t)(keyEnd - from) >= sizeof key || (size_t)(saidEnd - said) >= sizeof text) continue;
        memcpy(key, from, (size_t)(keyEnd - from));
        key[keyEnd - from] = 0;
        memcpy(text, said, (size_t)(saidEnd - said));
        text[saidEnd - said] = 0;
        if (isSameWord(key, "secure")) isSecure = 1;
        else if (isSameWord(key, "httponly")) isHttpOnly = 1;
        else if (isSameWord(key, "samesite")) { isStrict = isSameWord(text, "strict"); isForAll = isSameWord(text, "none"); }
        else if (isSameWord(key, "path")) strcpy(path, text[0] == '/' ? text : "");
        else if (isSameWord(key, "domain")) {
            const char *own = text[0] == '.' ? text + 1 : text;
            if (strlen(own) >= sizeof domain) return;
            for (size_t index = 0; index <= strlen(own); index++) domain[index] = (char)tolower((unsigned char)own[index]);
        } else if (isSameWord(key, "max-age")) {
            if (!isdigit((unsigned char)text[0]) && text[0] != '-') continue;
            hasAge = 1;
            expires = text[0] == '-' || strspn(text, "0") == strlen(text) ? 1 : strlen(text) > 8 ? now + LONGEST_LIFE : now + (uint32_t)atoi(text);
        } else if (isSameWord(key, "expires") && !hasAge) expires = readTime(text, expires);
    }
    if (expires > now + LONGEST_LIFE) expires = now + LONGEST_LIFE;
    if (domain[0] && strcmp(domain, place.host) == 0 && isShared(domain)) domain[0] = 0;
    if (domain[0] && (!isBelow(place.host, domain) || isShared(domain))) return;   // of somebody else, or of everybody
    if (isSecure && !place.isSecure) return;
    if (isForAll && !isSecure) isForAll = 0;
    if (!path[0]) { // the folder of what was asked for
        char *slash = strrchr(place.path, '/');
        if (slash == place.path) slash++;
        *slash = 0;
        if (strlen(place.path) >= sizeof path) return;
        strcpy(path, place.path);
    }
    int isSecureName = nameEnd - name > 9 && strncmp(name, "__Secure-", 9) == 0, isHostName = nameEnd - name > 7 && strncmp(name, "__Host-", 7) == 0;
    if ((isSecureName || isHostName) && !isSecure) return;
    if (isHostName && (domain[0] || strcmp(path, "/") != 0)) return;
    Cookie *cookie = calloc(1, sizeof *cookie);
    if (!cookie) return;
    const char *owner = domain[0] ? domain : place.host;
    *cookie = (Cookie){ .domain = copyOf(owner, strlen(owner)), .path = copyOf(path, strlen(path)), .name = copyOf(name, (size_t)(nameEnd - name)), .value = copyOf(value, (size_t)(valueEnd - value)),
                        .isHostOnly = !domain[0], .isSecure = isSecure, .isHttpOnly = isHttpOnly, .isStrict = isStrict, .isForAll = isForAll, .created = now, .expires = expires };
    if (!place.isSecure) for (const Cookie *other = jar->first; other; other = other->next) // one that came safely is not replaced by one that did not
        if (other->isSecure && strcmp(other->name, cookie->name) == 0 && (isBelow(other->domain, cookie->domain) || isBelow(cookie->domain, other->domain))) { freeCookie(cookie); return; }
    if (expires <= now) { dropCookie(jar, cookie); freeCookie(cookie); } else putCookie(jar, cookie);
}

// MARK: - What they are told

static int compareCookies(const void *left, const void *right) {
    const Cookie *one = *(const Cookie *const *)left, *other = *(const Cookie *const *)right;
    size_t length = strlen(one->path), otherLength = strlen(other->path);
    if (length != otherLength) return length > otherLength ? -1 : 1;
    if (one->created != other->created) return one->created < other->created ? -1 : 1;
    return strcmp(one->name, other->name);
}

void addCookies(const Jar *jar, const char *address, enum Reach reach, uint32_t now, Buffer *header) {
    Place place;
    const Cookie **found = NULL;
    int count = 0;
    if (!readPlace(address, &place)) return;
    for (const Cookie *cookie = jar->first; cookie; cookie = cookie->next) {
        size_t length = strlen(cookie->path);
        if (cookie->isHostOnly ? strcmp(cookie->domain, place.host) != 0 : !isBelow(place.host, cookie->domain)) continue;
        if (strncmp(place.path, cookie->path, length) != 0 || (cookie->path[length - 1] != '/' && place.path[length] && place.path[length] != '/')) continue;
        if (cookie->expires <= now || (cookie->isSecure && !place.isSecure)) continue;
        if ((reach == ReachFollowed && cookie->isStrict) || (reach == ReachSent && !cookie->isForAll) || (reach == ReachScript && cookie->isHttpOnly)) continue;
        found = growList(found, count, sizeof *found);
        found[count++] = cookie;
    }
    if (count > 1) qsort(found, (size_t)count, sizeof *found, compareCookies);
    for (int index = 0; index < count; index++) {
        if (index) addToBuffer(header, "; ", 2);
        addToBuffer(header, found[index]->name, strlen(found[index]->name));
        addToBuffer(header, "=", 1);
        addToBuffer(header, found[index]->value, strlen(found[index]->value));
    }
    free(found);
}

// MARK: - As a file: a line for each, its parts separated by tabs

void writeJar(const Jar *jar, Buffer *text) {
    addToBuffer(text, "X51 cookies 1\n", 14);
    for (const Cookie *cookie = jar->first; cookie; cookie = cookie->next) {
        char head[64];
        if (strchr(cookie->value, '\t') || strchr(cookie->name, '\t') || strchr(cookie->path, '\t')) continue;
        int length = snprintf(head, sizeof head, "%d\t%u\t%u\t", cookie->isHostOnly | cookie->isSecure << 1 | cookie->isHttpOnly << 2 | cookie->isStrict << 3 | cookie->isForAll << 4, (unsigned)cookie->created, (unsigned)cookie->expires);
        addToBuffer(text, head, (size_t)length);
        const char *const parts[] = { cookie->domain, "\t", cookie->path, "\t", cookie->name, "\t", cookie->value, "\n" };
        for (int index = 0; index < 8; index++) addToBuffer(text, parts[index], strlen(parts[index]));
    }
}

void readJar(Jar *jar, const char *text, uint32_t now) {
    Cookie **last = &jar->first;
    freeJar(jar);
    if (strncmp(text, "X51 cookies 1\n", 14) != 0) return;
    for (const char *line = text + 14, *end; (end = strchr(line, '\n')); line = end + 1) {
        const char *parts[8], *from = line;
        int count = 0;
        for (parts[count++] = from; count < 8 && (from = memchr(from, '\t', (size_t)(end - from))); from++) parts[count++] = from + 1;
        if (count != 7) continue;
        parts[7] = end + 1;
        char *copies[4];
        int flags = atoi(parts[0]);
        uint32_t created = (uint32_t)strtoul(parts[1], NULL, 10), expires = (uint32_t)strtoul(parts[2], NULL, 10);
        if (expires <= now || parts[3][0] == '\t' || parts[4][0] != '/') continue;
        Cookie *cookie = calloc(1, sizeof *cookie);
        if (!cookie) return;
        for (int index = 0; index < 4; index++) copies[index] = copyOf(parts[3 + index], (size_t)(parts[4 + index] - parts[3 + index]) - 1);
        *cookie = (Cookie){ copies[0], copies[1], copies[2], copies[3], flags & 1, flags >> 1 & 1, flags >> 2 & 1, flags >> 3 & 1, flags >> 4 & 1, created, expires, NULL };
        *last = cookie;
        last = &cookie->next;
    }
}
