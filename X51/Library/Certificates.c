// Certificates: reading them (DER), and finding a way from a server's to one that is trusted.
#include <ctype.h>
#include <string.h>
#include "Certificates.h"

#define LONGEST_CHAIN 8
#define LARGEST_LIST 16
#define SIGNATURE_LIMIT 24          // checked for one server: a list made to keep this busy ends here

// MARK: - DER: a tag, a length, and that many bytes

enum Tag { TagBoolean = 1, TagInteger = 2, TagBits = 3, TagBytes = 4, TagName = 6, TagUTCTime = 23, TagTime = 24, TagSequence = 0x30, TagSet = 0x31 };

// Takes the first thing off `from`. Its tag, 0 if there is none or it is damaged.
static int takeAny(Span *from, Span *content, Span *whole) {
    const uint8_t *bytes = from->bytes;
    size_t header = 2, length;
    if (from->length < 2 || (bytes[0] & 31) == 31) return 0;
    length = bytes[1];
    if (length >= 0x80) {
        size_t count = length & 0x7F;
        if (count < 1 || count > 3 || from->length < 2 + count || !bytes[2]) return 0;
        length = 0;
        for (size_t index = 0; index < count; index++) length = length << 8 | bytes[2 + index];
        if (length < 0x80) return 0;        // there is a shorter way to write it, and only that is allowed
        header += count;
    }
    if (length > from->length - header) return 0;
    if (content) *content = (Span){ bytes + header, length };
    if (whole) *whole = (Span){ bytes, header + length };
    from->bytes += header + length;
    from->length -= header + length;
    return bytes[0];
}

static int take(Span *from, int tag, Span *content) { return from->length && from->bytes[0] == tag && takeAny(from, content, NULL) == tag; }
static int isEqual(Span a, Span b) { return a.length == b.length && memcmp(a.bytes, b.bytes, a.length) == 0; }
#define IS(span, text) ((span).length == sizeof text - 1 && memcmp((span).bytes, text, sizeof text - 1) == 0)

// MARK: - A certificate

typedef struct {
    Span whole, signedPart, issuer, subject, signature, names, constraints;
    enum HashKind hash;
    int signsWithRSA, signsWithCurve;
    int64_t begins, ends;
    PublicKey key;
    int isAuthority, authoritiesBelow;      // -1: any number
    int mayIssue, mayServe, isStrange;      // strange: it demands something not known here
} Certificate;

static int64_t readTime(int tag, Span text) {
    int digits[14], place = 0, skipped = tag == TagUTCTime ? 2 : 0;
    if (text.length != (size_t)(15 - skipped) || text.bytes[text.length - 1] != 'Z') return -1;
    for (int index = 0; index < 14 - skipped; index++) { if (!isdigit(text.bytes[index])) return -1; digits[skipped + place++] = text.bytes[index] - '0'; }
    if (skipped) { digits[0] = digits[2] >= 5 ? 1 : 2; digits[1] = digits[0] == 1 ? 9 : 0; }
    int year = digits[0] * 1000 + digits[1] * 100 + digits[2] * 10 + digits[3], month = digits[4] * 10 + digits[5], day = digits[6] * 10 + digits[7];
    int hour = digits[8] * 10 + digits[9], minute = digits[10] * 10 + digits[11], second = digits[12] * 10 + digits[13];
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return -1;
    // Years that begin in March have the day that comes and goes at their end.
    if (month <= 2) { month += 12; year--; }
    int64_t days = 365LL * year + year / 4 - year / 100 + year / 400 + (153 * (month - 3) + 2) / 5 + day - 1 - 719468;
    return days * 86400 + hour * 3600 + minute * 60 + second;
}

static int readSignatureKind(Span algorithm, Certificate *certificate) {
    Span name;
    if (!take(&algorithm, TagName, &name)) return 0;
    if (name.length == 9 && memcmp(name.bytes, "\x2A\x86\x48\x86\xF7\x0D\x01\x01", 8) == 0 && name.bytes[8] >= 11 && name.bytes[8] <= 13) {
        certificate->signsWithRSA = 1;
        certificate->hash = (enum HashKind)(name.bytes[8] - 11);
    }
    if (name.length == 8 && memcmp(name.bytes, "\x2A\x86\x48\xCE\x3D\x04\x03", 7) == 0 && name.bytes[7] >= 2 && name.bytes[7] <= 4) {
        certificate->signsWithCurve = 1;
        certificate->hash = (enum HashKind)(name.bytes[7] - 2);
    }
    return 1;       // others are only of no use
}

static int readKey(Span information, PublicKey *key) {
    Span algorithm, name, parameter, bits;
    if (!take(&information, TagSequence, &algorithm) || !take(&algorithm, TagName, &name) || !take(&information, TagBits, &bits) || bits.length < 2 || bits.bytes[0]) return 0;
    bits.bytes++;
    bits.length--;
    memset(key, 0, sizeof *key);
    if (IS(name, "\x2A\x86\x48\x86\xF7\x0D\x01\x01\x01")) {
        Span numbers;
        if (!take(&bits, TagSequence, &numbers) || !take(&numbers, TagInteger, &key->modulus) || !take(&numbers, TagInteger, &key->exponent)) return 0;
        key->kind = KeyRSA;
    } else if (IS(name, "\x2A\x86\x48\xCE\x3D\x02\x01") && take(&algorithm, TagName, &parameter)) {
        key->kind = IS(parameter, "\x2A\x86\x48\xCE\x3D\x03\x01\x07") ? KeyCurve256 : IS(parameter, "\x2B\x81\x04\x00\x22") ? KeyCurve384 : KeyOther;
        key->point = bits;
        if (key->kind != KeyOther && bits.length != (key->kind == KeyCurve256 ? 65u : 97u)) return 0;
    }
    return 1;
}

static int readExtension(Span extension, Certificate *certificate) {
    Span name, critical = { NULL, 0 }, value, content;
    if (!take(&extension, TagName, &name)) return 0;
    take(&extension, TagBoolean, &critical);
    if (!take(&extension, TagBytes, &value)) return 0;
    int isCritical = critical.length == 1 && critical.bytes[0];
    if (IS(name, "\x55\x1D\x13")) {         // basic constraints
        Span isAuthority = { NULL, 0 }, limit;
        if (!take(&value, TagSequence, &content)) return 0;
        take(&content, TagBoolean, &isAuthority);
        certificate->isAuthority = isAuthority.length == 1 && isAuthority.bytes[0];
        if (take(&content, TagInteger, &limit)) certificate->authoritiesBelow = limit.length == 1 && limit.bytes[0] < 128 ? limit.bytes[0] : 0;
    } else if (IS(name, "\x55\x1D\x0F")) {  // key usage; bit 5: signs certificates
        if (!take(&value, TagBits, &content) || content.length < 1) return 0;
        certificate->mayIssue = content.length > 1 && content.bytes[1] & 4;
        if (!(content.length > 1 && content.bytes[1] & 0x80)) certificate->mayServe = 0;     // bit 0: signs what is sent
    } else if (IS(name, "\x55\x1D\x25")) {  // what for: servers, or anything
        int serves = 0;
        Span purpose;
        if (!take(&value, TagSequence, &content)) return 0;
        while (take(&content, TagName, &purpose)) serves |= IS(purpose, "\x2B\x06\x01\x05\x05\x07\x03\x01") || IS(purpose, "\x55\x1D\x25\x00");
        if (!serves) certificate->mayServe = certificate->mayIssue = 0;
    } else if (IS(name, "\x55\x1D\x11")) {
        if (!take(&value, TagSequence, &certificate->names)) return 0;
    } else if (IS(name, "\x55\x1D\x1E")) {
        if (!take(&value, TagSequence, &certificate->constraints)) return 0;
    } else if (isCritical && !IS(name, "\x55\x1D\x20")) certificate->isStrange = 1;      // policies are not asked for here
    return 1;
}

// Whether it could be read, which says nothing about whether it is true.
static int readCertificate(Span bytes, Certificate *certificate) {
    Span outer, inner, part, inside, extensions, algorithm;
    memset(certificate, 0, sizeof *certificate);
    certificate->whole = bytes;
    certificate->authoritiesBelow = -1;
    certificate->mayIssue = certificate->mayServe = 1;
    if (!take(&bytes, TagSequence, &outer) || bytes.length) return 0;
    if (!outer.length || outer.bytes[0] != TagSequence || !takeAny(&outer, &inner, &certificate->signedPart)) return 0;
    if (!take(&outer, TagSequence, &algorithm) || !readSignatureKind(algorithm, certificate) || !take(&outer, TagBits, &certificate->signature) || certificate->signature.length < 2 || certificate->signature.bytes[0]) return 0;
    certificate->signature.bytes++;
    certificate->signature.length--;
    if (take(&inner, 0xA0, &part) && !(take(&part, TagInteger, &inside) && inside.length == 1 && inside.bytes[0] == 2)) return 0;      // version 3
    if (!take(&inner, TagInteger, &part) || !take(&inner, TagSequence, &part) || !isEqual(part, algorithm)) return 0;     // the kind of signature stands in it twice
    if (!take(&inner, TagSequence, &certificate->issuer) || !take(&inner, TagSequence, &part)) return 0;
    for (int index = 0; index < 2; index++) {
        int tag = takeAny(&part, &inside, NULL);
        if (tag != TagUTCTime && tag != TagTime) return 0;
        *(index ? &certificate->ends : &certificate->begins) = readTime(tag, inside);
    }
    if (certificate->begins < 0 || certificate->ends < 0) return 0;
    if (!take(&inner, TagSequence, &certificate->subject) || !take(&inner, TagSequence, &part) || !readKey(part, &certificate->key)) return 0;
    while (inner.length) {
        int tag = takeAny(&inner, &part, NULL);
        if (!tag) return 0;
        if (tag != 0xA3) continue;
        if (!take(&part, TagSequence, &extensions)) return 0;
        while (extensions.length) if (!take(&extensions, TagSequence, &inside) || !readExtension(inside, certificate)) return 0;
    }
    return 1;
}

int isSignedWithKey(const PublicKey *key, enum HashKind kind, const uint8_t *hash, Span signature, int isPSS) {
    if (key->kind == KeyRSA) return isSignedWithRSA(key->modulus.bytes, key->modulus.length, key->exponent.bytes, key->exponent.length, kind, hash, signature.bytes, signature.length, isPSS);
    Span numbers, r, s;
    if (key->kind == KeyOther || isPSS || !take(&signature, TagSequence, &numbers) || signature.length || !take(&numbers, TagInteger, &r) || !take(&numbers, TagInteger, &s) || numbers.length) return 0;
    if (!r.length || !s.length || r.bytes[0] & 0x80 || s.bytes[0] & 0x80) return 0;
    return isSignedWithCurve(key->kind == KeyCurve256 ? 32 : 48, key->point.bytes, hash, hashLength(kind), r.bytes, r.length, s.bytes, s.length);
}

static void hashPart(Hash *hash, Span part) {
    uint32_t length = (uint32_t)part.length;        // so that no other parts make the same row of bytes
    addToHash(hash, &length, sizeof length);
    addToHash(hash, part.bytes, part.length);
}

// Many servers have the same few issuers. A program that meets them again remembers which signatures
// were good, by a hash of the key, of what was signed and of the signature.
#define REMEMBERED 32
static int isIssuedBy(const Certificate *certificate, const Certificate *authority) {
    static uint8_t known[REMEMBERED][32];
    static int knownCount;
    uint8_t hash[LONGEST_HASH], name[32];
    const PublicKey *key = &authority->key;
    uint32_t kinds[2] = { (uint32_t)certificate->hash, (uint32_t)key->kind };
    Hash all;
    if (certificate->signsWithRSA ? key->kind != KeyRSA : !certificate->signsWithCurve || key->kind == KeyRSA) return 0;
    hashBytes(certificate->hash, certificate->signedPart.bytes, certificate->signedPart.length, hash);
    beginHash(&all, Hash256);
    addToHash(&all, kinds, sizeof kinds);
    hashPart(&all, key->modulus);
    hashPart(&all, key->exponent);
    hashPart(&all, key->point);
    hashPart(&all, (Span){ hash, hashLength(certificate->hash) });
    hashPart(&all, certificate->signature);
    finishHash(&all, name);
    for (int index = 0; index < knownCount && index < REMEMBERED; index++) if (memcmp(known[index], name, sizeof name) == 0) return 1;
    if (!isSignedWithKey(key, certificate->hash, hash, certificate->signature, 0)) return 0;
    memcpy(known[knownCount++ % REMEMBERED], name, sizeof name);
    return 1;
}

// MARK: - Names

enum { NameOfHost = 0x82, NameAddress = 0x87 };

static int isSameText(const uint8_t *a, const char *b, size_t length) {
    for (size_t index = 0; index < length; index++) if (tolower(a[index]) != tolower((unsigned char)b[index])) return 0;
    return 1;
}

// "*." at the start stands for one part of the name.
static int isNameOf(Span name, const char *host, size_t length) {
    if (name.length > 2 && name.bytes[0] == '*' && name.bytes[1] == '.') {
        const char *dot = memchr(host, '.', length);
        if (!dot || dot == host || !memchr(name.bytes + 2, '.', name.length - 2)) return 0;
        length -= (size_t)(dot - host);
        host = dot;
        name.bytes++;
        name.length--;
    }
    return name.length == length && isSameText(name.bytes, host, length);
}

static int readHostAddress(const char *host, uint8_t address[4]) {
    for (int part = 0; part < 4; part++) {
        int number = 0, digits = 0;
        for (; isdigit((unsigned char)*host) && digits < 4; host++, digits++) number = number * 10 + *host - '0';
        if (!digits || digits > 3 || number > 255 || *host != (part < 3 ? '.' : 0)) return 0;
        address[part] = (uint8_t)number;
        host++;
    }
    return 1;
}

static int isFor(const Certificate *certificate, const char *host, size_t length) {
    uint8_t address[4];
    int isAddress = readHostAddress(host, address);
    Span names = certificate->names, name;
    for (int tag; names.length && (tag = takeAny(&names, &name, NULL));) {
        if (isAddress ? tag == NameAddress && name.length == 4 && memcmp(name.bytes, address, 4) == 0 : tag == NameOfHost && isNameOf(name, host, length)) return 1;
    }
    return 0;
}

// Some authorities may only speak for certain names.
static int isWithinConstraints(const Certificate *authority, const char *host, size_t length) {
    Span constraints = authority->constraints, trees, tree, name;
    uint8_t address[4];
    if (!constraints.length) return 1;
    if (readHostAddress(host, address)) return 0;       // what they say about addresses is not read here
    for (int tag; constraints.length;) {
        int hasNames = 0, isInside = 0;
        if (!(tag = takeAny(&constraints, &trees, NULL))) return 0;
        while (trees.length) {
            if (!take(&trees, TagSequence, &tree)) return 0;
            if (takeAny(&tree, &name, NULL) != NameOfHost) continue;
            hasNames = 1;
            if (name.length && name.bytes[0] == '.') { name.bytes++; name.length--; }
            isInside |= name.length <= length && isSameText(name.bytes, host + length - name.length, name.length) && (name.length == length || !name.length || host[length - name.length - 1] == '.');
        }
        if (tag == 0xA0 ? hasNames && !isInside : isInside) return 0;
    }
    return 1;
}

// MARK: - The way to a trusted one

typedef struct {
    Certificate list[LARGEST_LIST];
    int count, signaturesChecked;
    const char *host;
    size_t hostLength;
    int64_t now;
    const Span *roots;
    int rootsCount;
    const char *problem;
} Search;

static int mayBeAbove(Search *search, const Certificate *authority, int authoritiesBelow) {
    const char *problem = NULL;
    if (!authority->isAuthority || !authority->mayIssue || authority->isStrange || (authority->authoritiesBelow >= 0 && authoritiesBelow > authority->authoritiesBelow)) problem = "it was issued by one who may not do that";
    else if (search->now < authority->begins || search->now > authority->ends) problem = "the certificate of its issuer has expired";
    else if (!isWithinConstraints(authority, search->host, search->hostLength)) problem = "its issuer may not speak for that name";
    if (problem) search->problem = problem;
    return !problem;
}

static int isTrusted(Search *search, const Certificate *certificate, unsigned used, int depth) {
    if (depth > LONGEST_CHAIN) return 0;
    for (int file = 0; file < search->rootsCount; file++) {
        Span roots = search->roots[file], whole;
        while (roots.length) {
            Certificate root;
            if (takeAny(&roots, NULL, &whole) != TagSequence) break;
            if (!readCertificate(whole, &root)) continue;
            if (depth == 0 && isEqual(root.whole, certificate->whole)) return 1;        // trusted by itself
            if (!isEqual(root.subject, certificate->issuer) || search->signaturesChecked++ >= SIGNATURE_LIMIT || !isIssuedBy(certificate, &root)) continue;
            if (mayBeAbove(search, &root, depth)) return 1;
        }
    }
    for (int index = 1; index < search->count; index++) {
        const Certificate *authority = &search->list[index];
        if (used >> index & 1 || !isEqual(authority->subject, certificate->issuer) || !mayBeAbove(search, authority, depth)) continue;
        if (search->signaturesChecked++ >= SIGNATURE_LIMIT || !isIssuedBy(certificate, authority)) continue;
        if (isTrusted(search, authority, used | 1u << index, depth + 1)) return 1;
    }
    return 0;
}

const char *checkCertificates(const Span *list, int count, const char *host, int64_t now, const Span *roots, int rootsCount, PublicKey *key) {
    static Search search;
    memset(&search, 0, sizeof search);
    search.host = host;
    search.hostLength = strlen(host);
    if (search.hostLength && host[search.hostLength - 1] == '.') search.hostLength--;
    search.now = now;
    search.roots = roots;
    search.rootsCount = rootsCount;
    if (!count || !readCertificate(list[0], &search.list[search.count++])) return "it cannot be read";
    for (int index = 1; index < count && search.count < LARGEST_LIST; index++) if (readCertificate(list[index], &search.list[search.count])) search.count++;
    const Certificate *own = &search.list[0];
    if (!isFor(own, search.host, search.hostLength)) return "it is for another name";
    if (now < own->begins) return "it is not valid yet";
    if (now > own->ends) return "it has expired";
    if (!own->mayServe || own->isStrange) return "it is not for servers";
    if (own->key.kind == KeyOther) return "its kind of key is not known here";
    if (!isTrusted(&search, own, 1, 0)) return search.problem ? search.problem : "nobody who is trusted here vouches for it";
    *key = own->key;
    return NULL;
}
