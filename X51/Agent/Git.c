// What has changed in a git repository, for /diff: what `git status --short` and `git diff HEAD` say.
// X51 has no git, so its files are read here, from the descriptions of their formats; nothing is
// written. Files that were renamed are shown as one that is gone and one that is new.
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Rows.h"

#define LARGEST_OBJECT (64u << 20)
#define MOST_LINES 200          // of the differences
#define KIND_LINK 0120000u
#define KIND_MODULE 0160000u    // another repository

typedef struct { uint8_t bytes[20]; } Identifier;
typedef struct { char *path; uint32_t mode; Identifier identifier; uint32_t size, seconds; int stage, isIntended, isSkipped; } Item;
typedef struct { Item *items; int count; } Items;
typedef struct { char path[X51_LONGEST_PATH]; X51Text index; uint32_t count; } Pack;
typedef struct {
    char root[X51_LONGEST_PATH], folder[X51_LONGEST_PATH], common[X51_LONGEST_PATH];    // common: of all its working folders
    Pack *packs;
    int packCount, knowsModes;
    uint32_t indexTime;
    X51Text *problem;
} Repository;

static int failWith(const Repository *repository, const char *format, const char *what) { if (!repository->problem->length) x51AddFormat(repository->problem, format, what); return 0; }
static uint32_t wordAt(const void *place) { const uint8_t *bytes = place; return (uint32_t)bytes[0] << 24 | (uint32_t)bytes[1] << 16 | (uint32_t)bytes[2] << 8 | bytes[3]; }

static int readBytes(const char *path, X51Text *bytes, uint32_t limit) {       // 0 or an error; of any kind
    int status = readFileUpTo(path, bytes, limit);
    return status == X51ErrorNotExecutable ? 0 : status;
}

static int join(char path[X51_LONGEST_PATH], const char *folder, const char *name) { return (size_t)snprintf(path, X51_LONGEST_PATH, "%s%s%s", folder, strcmp(folder, "/") == 0 ? "" : "/", name) < X51_LONGEST_PATH; }

// MARK: - SHA-1 (RFC 3174)

typedef struct { uint32_t state[5]; uint8_t block[64]; uint32_t length; } Digest;

static uint32_t turn(uint32_t value, int count) { return value << count | value >> (32 - count); }

static void digestBlock(Digest *digest) {
    uint32_t words[80], a = digest->state[0], b = digest->state[1], c = digest->state[2], d = digest->state[3], e = digest->state[4];
    for (int index = 0; index < 80; index++) words[index] = index < 16 ? wordAt(digest->block + 4 * index) : turn(words[index - 3] ^ words[index - 8] ^ words[index - 14] ^ words[index - 16], 1);
    for (int index = 0; index < 80; index++) {
        uint32_t mixed = index < 20 ? ((b & c) | (~b & d)) + 0x5A827999 : index < 40 ? (b ^ c ^ d) + 0x6ED9EBA1 : index < 60 ? ((b & c) | (b & d) | (c & d)) + 0x8F1BBCDC : (b ^ c ^ d) + 0xCA62C1D6;
        uint32_t next = turn(a, 5) + mixed + e + words[index];
        e = d; d = c; c = turn(b, 30); b = a; a = next;
    }
    digest->state[0] += a; digest->state[1] += b; digest->state[2] += c; digest->state[3] += d; digest->state[4] += e;
}

static void addToDigest(Digest *digest, const void *bytes, size_t count) {
    for (const uint8_t *place = bytes; count; count--) {
        digest->block[digest->length++ % 64] = *place++;
        if (digest->length % 64 == 0) digestBlock(digest);
    }
}

static void beginDigest(Digest *digest, uint32_t size) {       // of what is in a file
    char head[32];
    *digest = (Digest){ .state = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 } };
    addToDigest(digest, head, (size_t)snprintf(head, sizeof head, "blob %u", (unsigned)size) + 1);
}

static Identifier endDigest(Digest *digest) {
    const uint32_t length = digest->length;
    const uint8_t one = 0x80, zero = 0, bits[8] = { 0, 0, 0, (uint8_t)(length >> 29), (uint8_t)(length >> 21), (uint8_t)(length >> 13), (uint8_t)(length >> 5), (uint8_t)(length << 3) };
    Identifier identifier;
    addToDigest(digest, &one, 1);
    while (digest->length % 64 != 56) addToDigest(digest, &zero, 1);
    addToDigest(digest, bits, 8);
    for (int index = 0; index < 20; index++) identifier.bytes[index] = (uint8_t)(digest->state[index / 4] >> (24 - 8 * (index % 4)));
    return identifier;
}

static int readIdentifier(const char *text, Identifier *identifier) {
    for (int index = 0; index < 40; index++) {
        const char *digits = "0123456789abcdef", *digit = text[index] ? strchr(digits, text[index]) : NULL;
        if (!digit) return 0;
        identifier->bytes[index / 2] = (uint8_t)(identifier->bytes[index / 2] << 4 | (digit - digits));
    }
    return 1;
}
static const char *writeIdentifier(const Identifier *identifier, char text[41]) { for (int index = 0; index < 20; index++) snprintf(text + 2 * index, 3, "%02x", identifier->bytes[index]); return text; }
static int isSameIdentifier(const Identifier *left, const Identifier *right) { return memcmp(left, right, sizeof *left) == 0; }

// MARK: - Unpacking (RFC 1950 and 1951)

typedef struct { int file, hasFailed, bitCount; uint32_t bits; size_t place, count; uint8_t bytes[4096]; } Reader;
typedef struct { uint16_t counts[16], symbols[288]; } Code;

static uint32_t takeByte(Reader *reader) {
    if (reader->place == reader->count) {
        ssize_t count = reader->hasFailed ? 0 : read(reader->file, reader->bytes, sizeof reader->bytes);
        if (count <= 0) { reader->hasFailed = 1; return 0; }
        reader->place = 0;
        reader->count = (size_t)count;
    }
    return reader->bytes[reader->place++];
}
static uint32_t takeBits(Reader *reader, int count) {
    while (reader->bitCount < count) { reader->bits |= takeByte(reader) << reader->bitCount; reader->bitCount += 8; }
    uint32_t value = reader->bits & ((1u << count) - 1);
    reader->bits >>= count;
    reader->bitCount -= count;
    return value;
}

static void makeCode(Code *code, const uint8_t *lengths, int count) {
    uint16_t starts[16] = { 0 };
    memset(code, 0, sizeof *code);
    for (int index = 0; index < count; index++) code->counts[lengths[index]]++;
    code->counts[0] = 0;
    for (int length = 1; length < 15; length++) starts[length + 1] = (uint16_t)(starts[length] + code->counts[length]);
    for (int index = 0; index < count; index++) if (lengths[index]) code->symbols[starts[lengths[index]]++] = (uint16_t)index;
}
static int takeSymbol(Reader *reader, const Code *code) {
    int value = 0, first = 0, index = 0;
    for (int length = 1; length < 16; length++) {
        value |= (int)takeBits(reader, 1);
        int count = code->counts[length];
        if (value - count < first) return code->symbols[index + value - first];
        index += count;
        first = (first + count) << 1;
        value <<= 1;
    }
    reader->hasFailed = 1;
    return 0;
}

static void unpackCodes(Reader *reader, const Code *letters, const Code *distances, X51Text *output) {
    static const uint16_t lengthStarts[] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
    static const uint8_t lengthBits[] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
    static const uint16_t distanceStarts[] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
    while (!reader->hasFailed && !output->hasFailed && output->length <= LARGEST_OBJECT) {
        int symbol = takeSymbol(reader, letters);
        if (symbol == 256) return;
        if (symbol < 256) { const uint8_t byte = (uint8_t)symbol; x51AddBytes(output, &byte, 1); continue; }
        if (symbol > 285) break;
        uint32_t length = lengthStarts[symbol - 257] + takeBits(reader, lengthBits[symbol - 257]);
        int far = takeSymbol(reader, distances);
        if (far > 29) break;
        uint32_t distance = distanceStarts[far] + takeBits(reader, far < 4 ? 0 : far / 2 - 1);
        if (distance > output->length) break;
        for (; length && !output->hasFailed; length--) { const char byte = output->bytes[output->length - distance]; x51AddBytes(output, &byte, 1); }
    }
    reader->hasFailed = 1;
}

static int unpack(Reader *reader, X51Text *output) {
    static const uint8_t order[] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    uint32_t head = takeByte(reader) << 8;
    head |= takeByte(reader);
    if (head % 31 || (head >> 8 & 15) != 8 || head & 0x20) return 0;
    for (int isLast = 0; !isLast && !reader->hasFailed;) {
        uint8_t lengths[320] = { 0 };
        Code letters, distances;
        isLast = (int)takeBits(reader, 1);
        uint32_t kind = takeBits(reader, 2);
        if (kind == 0) {
            reader->bits = 0;
            reader->bitCount = 0;
            uint32_t length = takeByte(reader);
            length |= takeByte(reader) << 8;
            takeByte(reader); takeByte(reader);
            for (; length && !reader->hasFailed && !output->hasFailed; length--) { const uint8_t byte = (uint8_t)takeByte(reader); x51AddBytes(output, &byte, 1); }
            continue;
        }
        if (kind == 3) return 0;
        int letterCount = 288, distanceCount = 30;
        if (kind == 1) for (int index = 0; index < 318; index++) lengths[index] = index < 144 ? 8 : index < 256 ? 9 : index < 280 ? 7 : index < 288 ? 8 : 5;
        else {
            uint8_t first[19] = { 0 };
            letterCount = 257 + (int)takeBits(reader, 5);
            distanceCount = 1 + (int)takeBits(reader, 5);
            int count = 4 + (int)takeBits(reader, 4);
            if (letterCount > 286 || distanceCount > 30) return 0;
            for (int index = 0; index < count; index++) first[order[index]] = (uint8_t)takeBits(reader, 3);
            makeCode(&letters, first, 19);
            for (int index = 0; index < letterCount + distanceCount && !reader->hasFailed;) {
                int symbol = takeSymbol(reader, &letters), times = 1;
                uint8_t length = symbol < 16 ? (uint8_t)symbol : 0;
                if (symbol == 16) { if (!index) return 0; length = lengths[index - 1]; times = 3 + (int)takeBits(reader, 2); }
                else if (symbol == 17) times = 3 + (int)takeBits(reader, 3);
                else if (symbol == 18) times = 11 + (int)takeBits(reader, 7);
                if (index + times > letterCount + distanceCount) return 0;
                while (times--) lengths[index++] = length;
            }
        }
        makeCode(&letters, lengths, letterCount);
        makeCode(&distances, lengths + letterCount, distanceCount);
        unpackCodes(reader, &letters, &distances, output);
    }
    return !reader->hasFailed && !output->hasFailed;
}

// MARK: - Objects: each in a file of its own, or many in a pack, there often as the difference from another

enum { ObjectCommit = 1, ObjectTree, ObjectBlob, ObjectTag, ObjectNear = 6, ObjectFar };     // the last two: a difference
static int readObject(Repository *repository, const Identifier *identifier, X51Text *output, int depth);

static Reader *openReader(const char *path, long offset) {
    int file = open(path, O_RDONLY | O_CLOEXEC);
    if (file < 0) return NULL;
    Reader *reader = mustHave(calloc(1, sizeof *reader));
    reader->file = file;
    if (offset && lseek(file, offset, 0) < 0) reader->hasFailed = 1;
    return reader;
}
static void closeReader(Reader *reader) { close(reader->file); free(reader); }

static void readPacks(Repository *repository) {
    char folder[X51_LONGEST_PATH];
    DIR *directory = join(folder, repository->common, "objects/pack") ? opendir(folder) : NULL;
    struct dirent *entry;
    while (directory && (entry = readdir(directory))) {
        Pack pack = { "", { 0 }, 0 };
        size_t length = strlen(entry->d_name);
        if (length < 5 || strcmp(entry->d_name + length - 4, ".idx") != 0 || !join(pack.path, folder, entry->d_name)) continue;
        if (readBytes(pack.path, &pack.index, LARGEST_OBJECT) == 0 && pack.index.length >= 1032 && wordAt(pack.index.bytes) == 0xFF744F63 && wordAt(pack.index.bytes + 4) == 2) pack.count = wordAt(pack.index.bytes + 1028);
        if (!pack.count || pack.count > pack.index.length / 28 || pack.index.length < 1032 + (size_t)28 * pack.count) { x51FreeText(&pack.index); continue; }
        strcpy(pack.path + strlen(pack.path) - 4, ".pack");
        repository->packs = mustHave(realloc(repository->packs, (size_t)(repository->packCount + 1) * sizeof *repository->packs));
        repository->packs[repository->packCount++] = pack;
    }
    if (directory) closedir(directory);
}

static uint64_t takeSize(const X51Text *text, size_t *place) {
    uint64_t value = 0;
    for (int shift = 0; *place < text->length && shift < 63; shift += 7) {
        uint8_t byte = (uint8_t)text->bytes[(*place)++];
        value |= (uint64_t)(byte & 127) << shift;
        if (byte < 128) break;
    }
    return value;
}

// Pieces of the other one, and new ones between them.
static int applyDifference(const X51Text *other, const X51Text *difference, X51Text *output) {
    size_t place = 0;
    if (takeSize(difference, &place) != other->length) return 0;
    const uint64_t size = takeSize(difference, &place);
    while (place < difference->length && !output->hasFailed && output->length <= LARGEST_OBJECT) {
        const uint8_t sign = (uint8_t)difference->bytes[place++];
        size_t values[2] = { 0, 0 };                    // where the piece begins, and how long it is
        if (!sign) return 0;
        if (sign < 128) {
            if (place + sign > difference->length) return 0;
            x51AddBytes(output, difference->bytes + place, sign);
            place += sign;
            continue;
        }
        for (int bit = 0; bit < 7; bit++) if (sign & 1 << bit) { if (place == difference->length) return 0; values[bit >= 4] |= (size_t)(uint8_t)difference->bytes[place++] << 8 * (bit % 4); }
        if (!values[1]) values[1] = 0x10000;
        if (values[0] > other->length || values[1] > other->length - values[0]) return 0;
        x51AddBytes(output, other->bytes + values[0], values[1]);
    }
    return output->length == size && !output->hasFailed;
}

static int readPacked(Repository *repository, const char *path, uint32_t offset, X51Text *output, int depth) {
    Reader *reader = openReader(path, (long)offset);
    X51Text difference = { 0 }, other = { 0 };
    Identifier identifier;
    if (!reader) return 0;
    uint32_t byte = takeByte(reader), back = 0;
    const int kind = (int)(byte >> 4 & 7);
    int result = 0, hasOther = 0;
    while (byte & 128) byte = takeByte(reader);         // how large it is
    if (kind == ObjectNear) for (byte = takeByte(reader), back = byte & 127; byte & 128 && !reader->hasFailed;) { byte = takeByte(reader); back = (back + 1) << 7 | (byte & 127); }
    if (kind == ObjectFar) for (int index = 0; index < 20; index++) identifier.bytes[index] = (uint8_t)takeByte(reader);
    const int isGood = unpack(reader, kind > ObjectTag ? &difference : output);
    closeReader(reader);
    if (kind <= ObjectTag) return isGood ? kind : 0;
    if (isGood && depth < 200) {
        if (kind == ObjectNear) hasOther = back && back < offset ? readPacked(repository, path, offset - back, &other, depth + 1) : 0;
        else hasOther = readObject(repository, &identifier, &other, depth + 1);
    }
    if (hasOther && applyDifference(&other, &difference, output)) result = hasOther;
    x51FreeText(&difference);
    x51FreeText(&other);
    return result;
}

// What kind it is, 0: it cannot be read.
static int readObject(Repository *repository, const Identifier *identifier, X51Text *output, int depth) {
    static const char *const kinds[] = { "commit ", "tree ", "blob ", "tag " };
    char path[X51_LONGEST_PATH], name[41];
    writeIdentifier(identifier, name);
    if ((size_t)snprintf(path, sizeof path, "%s/objects/%.2s/%s", repository->common, name, name + 2) >= sizeof path) return 0;
    Reader *reader = openReader(path, 0);
    if (reader) {
        int isGood = unpack(reader, output), kind = 0;
        closeReader(reader);
        const char *end = isGood && output->length ? memchr(output->bytes, 0, output->length) : NULL;
        for (int index = 0; end && index < 4; index++) if (strncmp(output->bytes, kinds[index], strlen(kinds[index])) == 0) kind = index + 1;
        if (!kind) return 0;
        output->length -= (size_t)(end + 1 - output->bytes);
        memmove(output->bytes, end + 1, output->length + 1);
        return kind;
    }
    for (int index = 0; index < repository->packCount; index++) {
        const Pack *pack = &repository->packs[index];
        const char *bytes = pack->index.bytes, *names = bytes + 1032, *offsets = names + (size_t)24 * pack->count;
        uint32_t low = identifier->bytes[0] ? wordAt(bytes + 8 + 4 * (identifier->bytes[0] - 1)) : 0, high = wordAt(bytes + 8 + 4 * identifier->bytes[0]);
        if (high > pack->count) continue;
        while (low < high) {
            const uint32_t middle = low + (high - low) / 2;
            const int order = memcmp(names + (size_t)20 * middle, identifier->bytes, 20);
            if (order < 0) { low = middle + 1; continue; }
            if (order > 0) { high = middle; continue; }
            const uint32_t offset = wordAt(offsets + (size_t)4 * middle);
            return offset & 0x80000000 ? 0 : readPacked(repository, pack->path, offset, output, depth);     // beyond 2 GB
        }
    }
    return 0;
}

// MARK: - Which files there are: in the last commit, and in the index

static Item *addItem(Items *list, const char *path, size_t length) {
    if (list->count % 256 == 0) list->items = mustHave(realloc(list->items, (size_t)(list->count + 256) * sizeof *list->items));
    Item *item = &list->items[list->count++];
    *item = (Item){ .path = mustHave(malloc(length + 1)) };
    memcpy(item->path, path, length);
    item->path[length] = 0;
    return item;
}
static void freeItems(Items *list) { while (list->count) free(list->items[--list->count].path); free(list->items); }

static int compareItems(const void *left, const void *right) {
    const Item *first = left, *second = right;
    const int order = strcmp(first->path, second->path);
    return order ? order : first->stage - second->stage;
}

static int readTree(Repository *repository, const Identifier *identifier, const char *folder, Items *list, int depth) {
    X51Text tree = { 0 };
    char name[41];
    if (tend()) return failWith(repository, "%s", "interrupted");
    int isGood = depth < 100 && readObject(repository, identifier, &tree, 0) == ObjectTree;
    if (!isGood) failWith(repository, "could not read the tree %s of the last commit", writeIdentifier(identifier, name));
    for (size_t place = 0; isGood && place < tree.length;) {
        char *end;
        const uint32_t mode = (uint32_t)strtoul(tree.bytes + place, &end, 8);
        const char *start = end + 1;
        const size_t length = strlen(start), after = (size_t)(start - tree.bytes) + length + 1;
        if (*end != ' ' || after + 20 > tree.length) { isGood = failWith(repository, "%s", "a tree of the last commit is damaged"); break; }
        Identifier what;
        X51Text path = { 0 };
        memcpy(what.bytes, tree.bytes + after, 20);
        x51AddFormat(&path, "%s%s%s", folder, *folder ? "/" : "", start);
        if (mode == 040000) isGood = readTree(repository, &what, x51TextOf(&path), list, depth + 1);
        else { Item *item = addItem(list, x51TextOf(&path), path.length); item->mode = mode == 0100664 ? 0100644 : mode; item->identifier = what; }
        x51FreeText(&path);
        place = after + 20;
    }
    x51FreeText(&tree);
    return isGood;
}

// 0 and no problem: there is none yet.
static int readHead(Repository *repository, Identifier *identifier) {
    char path[X51_LONGEST_PATH], name[X51_LONGEST_PATH] = "";
    int isFound = 0;
    X51Text text = { 0 };
    if (!join(path, repository->folder, "HEAD") || readBytes(path, &text, 4096)) return failWith(repository, "%s cannot be read", path);
    for (int depth = 0; depth < 6 && strncmp(x51TextOf(&text), "ref: ", 5) == 0; depth++) {
        snprintf(name, sizeof name, "%.*s", (int)strcspn(text.bytes + 5, "\r\n"), text.bytes + 5);
        x51ClearText(&text);
        if (!join(path, repository->folder, name) || readBytes(path, &text, 4096)) { x51ClearText(&text); if (join(path, repository->common, name)) readBytes(path, &text, 4096); }
    }
    isFound = readIdentifier(x51TextOf(&text), identifier);
    x51ClearText(&text);
    if (!isFound && *name && join(path, repository->common, "packed-refs") && readBytes(path, &text, LARGEST_OBJECT) == 0) {
        for (const char *line = x51TextOf(&text); *line && !isFound; line += strcspn(line, "\n"), line += *line == '\n') {
            const size_t length = strcspn(line, "\r\n");
            isFound = length == 41 + strlen(name) && line[40] == ' ' && strncmp(line + 41, name, length - 41) == 0 && readIdentifier(line, identifier);
        }
    }
    x51FreeText(&text);
    return isFound;
}

static int readCommit(Repository *repository, const Identifier *commit, Items *list) {
    X51Text text = { 0 };
    Identifier tree;
    char name[41];
    int isGood = readObject(repository, commit, &text, 0) == ObjectCommit && strncmp(x51TextOf(&text), "tree ", 5) == 0 && readIdentifier(text.bytes + 5, &tree);
    x51FreeText(&text);
    if (!isGood) return failWith(repository, "could not read the last commit, %s", writeIdentifier(commit, name));
    if (!readTree(repository, &tree, "", list, 0)) return 0;
    if (list->count) qsort(list->items, (size_t)list->count, sizeof *list->items, compareItems);
    return 1;
}

static int readIndex(Repository *repository, Items *list) {
    char path[X51_LONGEST_PATH];
    struct X51FileInformation information;
    X51Text index = { 0 };
    if (!join(path, repository->folder, "index") || x51FileInformation(path, &information, 1) < 0) return 1;      // nothing was ever added
    repository->indexTime = information.modifiedTime;
    int status = readBytes(path, &index, LARGEST_OBJECT);
    if (status) { x51FreeText(&index); return failWith(repository, "the index: %s", strerror(status)); }
    const uint32_t version = index.length >= 32 ? wordAt(index.bytes + 4) : 0, count = version ? wordAt(index.bytes + 8) : 0;
    size_t place = 12;
    const size_t end = index.length > 20 ? index.length - 20 : 0;
    int isGood = version >= 2 && version <= 4 && strncmp(index.bytes, "DIRC", 4) == 0;
    for (uint32_t number = 0; isGood && number < count; number++) {
        const char *entry = index.bytes + place;
        if (place + 64 > end) { isGood = 0; break; }
        const uint32_t flags = (uint32_t)(uint8_t)entry[60] << 8 | (uint8_t)entry[61], more = flags & 0x4000 ? (uint32_t)(uint8_t)entry[62] << 8 | (uint8_t)entry[63] : 0;
        const char *name = entry + (flags & 0x4000 ? 64 : 62);
        X51Text whole = { 0 };
        if (version == 4) {         // the name is that of the one before, without so many bytes of its end, and more
            uint32_t byte = (uint8_t)*name++, cut = byte & 127;
            while (byte & 128) { byte = (uint8_t)*name++; cut = (cut + 1) << 7 | (byte & 127); }
            const char *before = list->count ? list->items[list->count - 1].path : "";
            if (cut <= strlen(before)) x51AddBytes(&whole, before, strlen(before) - cut); else isGood = 0;
        }
        const size_t length = strlen(name);
        x51AddText(&whole, name);
        Item *item = addItem(list, x51TextOf(&whole), whole.length);
        item->seconds = wordAt(entry + 8);
        item->mode = wordAt(entry + 24);
        item->size = wordAt(entry + 36);
        memcpy(item->identifier.bytes, entry + 40, 20);
        item->stage = (int)(flags >> 12 & 3);
        item->isIntended = (more & 0x2000) != 0;
        item->isSkipped = (more & 0x4000) != 0 || (flags & 0x8000) != 0;
        x51FreeText(&whole);
        const size_t used = (size_t)(name - entry) + length;
        place += version == 4 ? used + 1 : (used + 8) & ~(size_t)7;
        isGood &= place <= end;
    }
    // What has a small letter must be understood: parts of the index in another file, or whole folders in it.
    while (isGood && place + 8 <= end) { if (islower((unsigned char)index.bytes[place])) { failWith(repository, "%s", "the index is split or sparse, which cannot be read here"); isGood = 0; } else place += 8 + wordAt(index.bytes + place + 4); }
    x51FreeText(&index);
    return isGood ? 1 : failWith(repository, "%s", "the index cannot be read");
}

// MARK: - Files that are not in the index, without what .gitignore names

typedef struct { char *folder, *pattern; int isNegated, isForFolders, isAnywhere; } Rule;
typedef struct { Rule *rules; int ruleCount; const Items *index; char **found; int foundCount; } Search;

// * and ? within a part of a path, ** for any parts, [a-z], and \ before a letter that means itself.
static int fits(const char *pattern, const char *text) {
    for (; *pattern; pattern++) {
        if (*pattern == '*') {
            const char *rest = pattern + strspn(pattern, "*");
            if (rest - pattern > 1 && !*rest) return *text != 0;
            if (rest - pattern > 1 && *rest == '/') {
                for (rest++; ; text++) { if (fits(rest, text)) return 1; text += strcspn(text, "/"); if (!*text) return 0; }
            }
            for (;; text++) { if (fits(rest, text)) return 1; if (!*text || *text == '/') return 0; }
        }
        if (!*text) return 0;
        if (*pattern == '?') { if (*text == '/') return 0; x51ReadLetter(&text); continue; }
        if (*pattern == '[') {
            const char *place = pattern + 1;
            const int isOther = *place == '!' || *place == '^';
            int isIn = 0;
            place += isOther;
            for (int isFirst = 1; *place && (*place != ']' || isFirst); isFirst = 0) {
                if (*place == '\\' && place[1]) place++;
                const unsigned char first = (unsigned char)*place++;
                unsigned char last = first;
                if (*place == '-' && place[1] && place[1] != ']') { last = (unsigned char)place[1]; place += 2; }
                isIn |= (unsigned char)*text >= first && (unsigned char)*text <= last;
            }
            if (!*place || isIn == isOther || *text == '/') return 0;
            pattern = place;
            text++;
            continue;
        }
        if (*pattern == '\\' && pattern[1]) pattern++;
        if (*pattern != *text++) return 0;
    }
    return !*text;
}

static void addRules(Search *search, const char *folder, const char *path) {
    X51Text text = { 0 };
    if (readBytes(path, &text, LARGEST_FILE)) { x51FreeText(&text); return; }
    for (const char *line = x51TextOf(&text), *next; *line; line = next) {
        size_t length = strcspn(line, "\n");
        next = line + length + (line[length] == '\n');
        if (length && line[length - 1] == '\r') length--;
        while (length && line[length - 1] == ' ' && !(length > 1 && line[length - 2] == '\\')) length--;
        Rule rule = { NULL, NULL, 0, 0, 0 };
        if (!length || *line == '#') continue;
        if (*line == '!') { rule.isNegated = 1; line++; length--; }
        if (length && line[length - 1] == '/') { rule.isForFolders = 1; length--; }
        if (!length) continue;
        rule.isAnywhere = !memchr(line, '/', length);
        if (*line == '/') { line++; length--; }
        rule.pattern = mustHave(strndup(line, length));
        rule.folder = copyOf(folder);
        search->rules = mustHave(realloc(search->rules, (size_t)(search->ruleCount + 1) * sizeof *search->rules));
        search->rules[search->ruleCount++] = rule;
    }
    x51FreeText(&text);
}
static void dropRules(Search *search, int count) { while (search->ruleCount > count) { Rule *rule = &search->rules[--search->ruleCount]; free(rule->folder); free(rule->pattern); } }

static int isIgnored(const Search *search, const char *path, int isFolder) {
    for (int index = search->ruleCount - 1; index >= 0; index--) {      // the last one that fits counts
        const Rule *rule = &search->rules[index];
        const size_t length = strlen(rule->folder);
        const char *rest = path + (length ? length + 1 : 0), *name = strrchr(path, '/');
        if ((!rule->isForFolders || isFolder) && fits(rule->pattern, rule->isAnywhere ? name ? name + 1 : path : rest)) return !rule->isNegated;
    }
    return 0;
}

// 2: there is something below it, 1: it is itself in the index, 0: neither.
static int isKnown(const Items *index, const char *path) {
    const size_t length = strlen(path);
    int low = 0, high = index->count;
    while (low < high) { int middle = (low + high) / 2; if (strcmp(index->items[middle].path, path) < 0) low = middle + 1; else high = middle; }
    if (low < index->count && strcmp(index->items[low].path, path) == 0) return 1;
    for (; low < index->count && strncmp(index->items[low].path, path, length) == 0; low++) if (index->items[low].path[length] == '/') return 2;
    return 0;
}

static int compareNames(const void *left, const void *right) { return strcmp(*(char *const *)left, *(char *const *)right); }

// Notes the files of a folder that are not known; one with nothing known in it only itself, if there is anything.
static int searchFolder(Search *search, const char *folder, const char *relative, int asksOnly) {
    char path[X51_LONGEST_PATH];
    const int before = search->ruleCount;
    int hasAny = 0;
    struct dirent *entry;
    if (tend()) return 0;
    if (join(path, folder, ".gitignore")) addRules(search, relative, path);
    DIR *directory = opendir(folder);
    while (directory && !(asksOnly && hasAny) && (entry = readdir(directory))) {
        X51Text below = { 0 };
        const int isFolder = entry->d_type == X51KindDirectory;
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0 || strcmp(entry->d_name, ".git") == 0 || !join(path, folder, entry->d_name)) continue;
        if (!isFolder && entry->d_type != X51KindFile && entry->d_type != X51KindSymbolicLink) continue;
        x51AddFormat(&below, "%s%s%s", relative, *relative ? "/" : "", entry->d_name);
        const int known = asksOnly ? 0 : isKnown(search->index, x51TextOf(&below));
        int isNew = 0;
        if (known != 1 && !isIgnored(search, x51TextOf(&below), isFolder)) {
            if (known == 2 && isFolder) searchFolder(search, path, x51TextOf(&below), 0);
            else isNew = !isFolder || searchFolder(search, path, x51TextOf(&below), 1);
        }
        hasAny |= isNew;
        if (isNew && !asksOnly) {
            if (isFolder) x51AddText(&below, "/");
            if (search->foundCount % 64 == 0) search->found = mustHave(realloc(search->found, (size_t)(search->foundCount + 64) * sizeof *search->found));
            search->found[search->foundCount++] = copyOf(x51TextOf(&below));
        }
        x51FreeText(&below);
    }
    if (directory) closedir(directory);
    dropRules(search, before);
    return hasAny;
}

// MARK: - What is different

typedef struct { const char *path; const Item *old, *added; int stages, isThere; uint32_t mode; Identifier identifier; } Change;       // the last three: of the file as it is now

static void lookAtFile(const Repository *repository, Change *change) {
    char path[X51_LONGEST_PATH], target[X51_LONGEST_PATH];
    struct X51FileInformation information;
    Digest digest;
    const Item *item = change->added;
    change->mode = item->mode;
    change->identifier = item->identifier;
    change->isThere = 1;
    if (item->isSkipped) return;
    change->isThere = join(path, repository->root, change->path) && x51FileInformation(path, &information, 0) == 0
        && (item->mode == KIND_MODULE ? information.kind == X51KindDirectory : information.kind == X51KindFile || information.kind == X51KindSymbolicLink);
    if (!change->isThere || item->mode == KIND_MODULE) return;
    if (information.kind == X51KindSymbolicLink) {
        ssize_t length = readlink(path, target, sizeof target);
        change->mode = KIND_LINK;
        beginDigest(&digest, length > 0 ? (uint32_t)length : 0);
        if (length > 0) addToDigest(&digest, target, (size_t)length);
        change->identifier = endDigest(&digest);
        return;
    }
    if (repository->knowsModes || item->mode == KIND_LINK) change->mode = information.permissions & 0100 ? 0100755 : 0100644;
    // One that has not been touched since it was added need not be read.
    if (information.size == item->size && information.modifiedTime == item->seconds && item->seconds < repository->indexTime) return;
    int file = open(path, O_RDONLY | O_CLOEXEC);
    char bytes[8192];
    beginDigest(&digest, information.size);
    for (ssize_t count; file >= 0 && !tend() && (count = read(file, bytes, sizeof bytes)) > 0;) addToDigest(&digest, bytes, (size_t)count);
    if (file >= 0) close(file);
    change->identifier = endDigest(&digest);
}

static Change *findChanges(const Repository *repository, const Items *head, const Items *index, int *count) {
    Change *changes = mustHave(calloc((size_t)(head->count + index->count) + 1, sizeof *changes));
    *count = 0;
    for (int first = 0, second = 0; (first < head->count || second < index->count) && !tend();) {
        const Item *old = first < head->count ? &head->items[first] : NULL, *added = second < index->count ? &index->items[second] : NULL;
        const int order = !old ? 1 : !added ? -1 : strcmp(old->path, added->path);
        Change change = { .path = order <= 0 ? old->path : added->path, .old = order <= 0 ? old : NULL, .added = order >= 0 ? added : NULL };
        first += order <= 0;
        while (second < index->count && order >= 0 && strcmp(index->items[second].path, change.path) == 0) {      // several while a merge waits
            if (index->items[second].stage) change.stages |= 1 << (index->items[second].stage - 1);
            if (index->items[second].stage == 2) change.added = &index->items[second];
            second++;
        }
        if (change.added) lookAtFile(repository, &change);
        const int isStaged = !change.old != !change.added || (change.old && change.added && (change.old->mode != change.added->mode || !isSameIdentifier(&change.old->identifier, &change.added->identifier)));
        if (isStaged || change.stages || !change.isThere || change.mode != change.added->mode || !isSameIdentifier(&change.identifier, &change.added->identifier)) changes[(*count)++] = change;
    }
    return changes;
}

static char signOf(uint32_t oldMode, const Identifier *old, uint32_t mode, const Identifier *identifier) {
    return (oldMode & 0170000) != (mode & 0170000) ? 'T' : oldMode != mode || !isSameIdentifier(old, identifier) ? 'M' : ' ';
}

// As git writes a path: in quotes if there is something in it that could be taken for something else.
static void addPath(X51Text *output, const char *before, const char *path, int quotesBlanks) {
    static const char letters[] = "abtnvfr";            // from 7 on
    int isPlain = 1;
    for (const char *place = path; *place; place++) isPlain &= (unsigned char)*place >= ' ' && (unsigned char)*place < 127 && *place != '"' && *place != '\\' && !(quotesBlanks && *place == ' ');
    if (isPlain) { x51AddFormat(output, "%s%s", before, path); return; }
    x51AddFormat(output, "\"%s", before);
    for (const char *place = path; *place; place++) {
        const unsigned char byte = (unsigned char)*place;
        if (byte == '"' || byte == '\\') x51AddFormat(output, "\\%c", byte);
        else if (byte >= 7 && byte <= 13) x51AddFormat(output, "\\%c", letters[byte - 7]);
        else if (byte < ' ' || byte >= 127) x51AddFormat(output, "\\%03o", byte);
        else x51AddBytes(output, place, 1);
    }
    x51AddText(output, "\"");
}

static void addStatus(X51Text *output, char first, char second, const char *path, const char *here) {       // `here`: the working directory from the root, with a / at its end
    X51Text shown = { 0 };
    for (size_t length; *here && (length = strcspn(here, "/") + 1, strncmp(here, path, length) == 0); here += length) path += length;
    for (const char *place = here; *place; place++) if (*place == '/') x51AddText(&shown, "../");
    x51AddText(&shown, path);
    x51AddFormat(output, "%c%c ", first, second);
    addPath(output, "", shown.length ? shown.bytes : "./", 1);
    x51AddText(output, "\n");
    x51FreeText(&shown);
}

static void addStatusOf(X51Text *output, const Change *change, const char *here) {
    static const char *const merging[] = { "", "DD", "AU", "UD", "UA", "DU", "AA", "UU" };
    const Item *old = change->old, *added = change->added;
    if (change->stages) { addStatus(output, merging[change->stages][0], merging[change->stages][1], change->path, here); return; }
    char first = !added ? 'D' : added->isIntended ? ' ' : !old ? 'A' : signOf(old->mode, &old->identifier, added->mode, &added->identifier);
    char second = !added ? ' ' : !change->isThere ? 'D' : added->isIntended ? 'A' : signOf(added->mode, &added->identifier, change->mode, &change->identifier);
    addStatus(output, first, second, change->path, here);
}

// The lines that differ, with three around them, as others can apply them.
static void addHunks(X51Text *output, const X51Text *old, const X51Text *new) {
    int oldCount, newCount, count;
    FileLine *oldLines = readLines(x51TextOf(old), &oldCount, 1), *newLines = readLines(x51TextOf(new), &newCount, 1);
    Step *steps = findSteps(oldLines, oldCount, newLines, newCount, 20, &count, NULL);
    Step *sorted = mustHave(malloc((size_t)(count + 1) * sizeof *sorted));
    for (int start = 0, end; start < count; start = end + (end == start)) {
        for (end = start; end < count && steps[end].sign != ' ';) end++;
        int place = start;          // what is gone comes before what is new
        for (int pass = 0; pass < 2; pass++) for (int index = start; index < end; index++) if ((steps[index].sign == '+') == pass) sorted[place++] = steps[index];
        memcpy(steps + start, sorted + start, (size_t)(end - start) * sizeof *steps);
        // Where lines repeat, a change of one kind goes as far down as it can.
        for (int first = start; end > first && end < count && steps[end].sign == ' ' && steps[first].sign == steps[end - 1].sign && isSameLine(&steps[first].line, &steps[end].line); first++, end++) { steps[end].sign = steps[first].sign; steps[first].sign = ' '; }
    }
    int oldNumber = count ? steps[0].number : 1, newNumber = oldNumber;
    for (int start = 0; start < count;) {
        int end = start, last = -1;
        while (end < count && end < start + 4 && steps[end].sign == ' ') end++;
        if (end == count) break;
        if (end == start + 4) { start++; oldNumber++; newNumber++; continue; }
        for (int index = end; index < count && (last < 0 || index - last <= 7); index++) if (steps[index].sign != ' ') last = index;
        end = last + 4 < count ? last + 4 : count;
        int counts[2] = { 0, 0 };
        for (int index = start; index < end; index++) { counts[0] += steps[index].sign != '+'; counts[1] += steps[index].sign != '-'; }
        x51AddText(output, "@@ -");
        for (int side = 0; side < 2; side++) {
            x51AddFormat(output, "%s%d", side ? " +" : "", (side ? newNumber : oldNumber) - !counts[side]);
            if (counts[side] != 1) x51AddFormat(output, ",%d", counts[side]);
        }
        x51AddText(output, " @@");
        for (int index = oldNumber - 2; index >= 0; index--) {      // what it is in: the last line before that begins with a name
            const FileLine *line = &oldLines[index];
            int length = line->length < 80 ? line->length : 80;
            if (!isalpha((unsigned char)*line->text) && *line->text != '_' && *line->text != '$') continue;
            while (length && isspace((unsigned char)line->text[length - 1])) length--;
            x51AddFormat(output, " %.*s", length, line->text);
            break;
        }
        x51AddText(output, "\n");
        for (; start < end; start++) {
            const Step *step = &steps[start];
            x51AddBytes(output, &step->sign, 1);
            x51AddBytes(output, step->line.text, (size_t)step->line.length);
            if (!step->line.length || step->line.text[step->line.length - 1] != '\n') x51AddText(output, "\n\\ No newline at end of file\n");
            oldNumber += step->sign != '+';
            newNumber += step->sign != '-';
        }
    }
    free(sorted); free(steps); free(oldLines); free(newLines);
}

static int isText(const X51Text *bytes) { return !bytes->length || !memchr(bytes->bytes, 0, bytes->length < 8000 ? bytes->length : 8000); }
static void dropZeros(X51Text *text) { for (size_t index = 0; index < text->length; index++) if (!text->bytes[index]) text->bytes[index] = '?'; }

// `mode` 0: there is no such file on that side.
static void addDifferenceOf(Repository *repository, X51Text *output, const char *path, uint32_t oldMode, const Identifier *old, uint32_t mode, const Identifier *identifier) {
    X51Text bytes[2] = { { 0 }, { 0 } };
    char names[2][41], full[X51_LONGEST_PATH], target[X51_LONGEST_PATH];
    int isGood = 1;
    if (oldMode && mode && (oldMode & 0170000) != (mode & 0170000)) {   // another kind of thing: two changes
        addDifferenceOf(repository, output, path, oldMode, old, 0, NULL);
        addDifferenceOf(repository, output, path, 0, NULL, mode, identifier);
        return;
    }
    x51AddText(output, "diff --git ");
    addPath(output, "a/", path, 0);
    x51AddText(output, " ");
    addPath(output, "b/", path, 0);
    if (!oldMode) x51AddFormat(output, "\nnew file mode %o", (unsigned)mode);
    else if (!mode) x51AddFormat(output, "\ndeleted file mode %o", (unsigned)oldMode);
    else if (oldMode != mode) x51AddFormat(output, "\nold mode %o\nnew mode %o", (unsigned)oldMode, (unsigned)mode);
    x51AddText(output, "\n");
    if (oldMode && mode && isSameIdentifier(old, identifier)) return;
    strcpy(names[0], "0000000"); strcpy(names[1], "0000000");
    if (oldMode) writeIdentifier(old, names[0]);
    if (mode) writeIdentifier(identifier, names[1]);
    x51AddFormat(output, "index %.7s..%.7s", names[0], names[1]);
    if (oldMode == mode) x51AddFormat(output, " %o", (unsigned)mode);
    x51AddText(output, "\n");
    if (oldMode && readObject(repository, old, &bytes[0], 0) != ObjectBlob) { x51AddFormat(output, "(%s cannot be read)\n", names[0]); isGood = 0; }
    if (mode == KIND_LINK) {
        ssize_t length = join(full, repository->root, path) ? readlink(full, target, sizeof target) : 0;
        if (length > 0) x51AddBytes(&bytes[1], target, (size_t)length);
    } else if (mode) {
        int status = join(full, repository->root, path) ? readBytes(full, &bytes[1], LARGEST_FILE) : ENAMETOOLONG;
        if (status) { x51AddFormat(output, "(%s)\n", strerror(status)); isGood = 0; }
    }
    if (isGood && (bytes[0].length || bytes[1].length)) {
        const int areText = isText(&bytes[0]) && isText(&bytes[1]);
        x51AddText(output, areText ? "--- " : "Binary files ");
        if (oldMode) addPath(output, "a/", path, 0); else x51AddText(output, "/dev/null");
        if (areText && oldMode && strchr(path, ' ')) x51AddText(output, "\t");
        x51AddText(output, areText ? "\n+++ " : " and ");
        if (mode) addPath(output, "b/", path, 0); else x51AddText(output, "/dev/null");
        if (areText && mode && strchr(path, ' ')) x51AddText(output, "\t");
        x51AddText(output, areText ? "\n" : " differ\n");
        if (areText) { dropZeros(&bytes[0]); dropZeros(&bytes[1]); addHunks(output, &bytes[0], &bytes[1]); }
    }
    x51FreeText(&bytes[0]);
    x51FreeText(&bytes[1]);
}

// MARK: - The repository

static int isThere(const char *path) { struct X51FileInformation information; return x51FileInformation(path, &information, 1) == 0; }

// The one that the working directory is in. Whether there is one.
static int findRepository(Repository *repository) {
    char path[X51_LONGEST_PATH], name[2 * X51_LONGEST_PATH];
    X51Text text = { 0 };
    if (!getcwd(repository->root, sizeof repository->root)) return 0;
    while (!join(repository->folder, repository->root, ".git") || !isThere(repository->folder)) {
        char *slash = strrchr(repository->root, '/');
        if (!repository->root[1]) return 0;
        slash[slash == repository->root] = 0;
    }
    if (readBytes(repository->folder, &text, 4096) == 0 && strncmp(x51TextOf(&text), "gitdir: ", 8) == 0) {       // a file that says where it is
        const char *target = text.bytes + 8;
        snprintf(name, sizeof name, "%s%s%.*s", *target == '/' ? "" : repository->root, *target == '/' ? "" : "/", (int)strcspn(target, "\r\n"), target);
        makeAbsolute(name, repository->folder);
    }
    strcpy(repository->common, repository->folder);
    x51ClearText(&text);
    if (join(path, repository->folder, "commondir") && readBytes(path, &text, 4096) == 0 && text.length) {
        snprintf(name, sizeof name, "%s%s%.*s", text.bytes[0] == '/' ? "" : repository->folder, text.bytes[0] == '/' ? "" : "/", (int)strcspn(text.bytes, "\r\n"), text.bytes);
        makeAbsolute(name, repository->common);
    }
    repository->knowsModes = 1;
    x51ClearText(&text);
    if (join(path, repository->common, "config") && readBytes(path, &text, LARGEST_FILE) == 0) {
        for (const char *line = x51TextOf(&text); *line; line += strcspn(line, "\n"), line += *line == '\n') {
            const char *key = line + strspn(line, " \t"), *value = key + strcspn(key, "=\n");
            if (*value != '=') continue;
            value += 1 + strspn(value + 1, " \t");
            if (strncasecmp(key, "filemode", 8) == 0) repository->knowsModes = strncasecmp(value, "false", 5) != 0;
            if (strncasecmp(key, "objectformat", 12) == 0 && strncasecmp(value, "sha256", 6) == 0) failWith(repository, "%s", "the repository uses SHA-256, which cannot be read here");
            if (strncasecmp(key, "refstorage", 10) == 0 && strncasecmp(value, "files", 5) != 0) failWith(repository, "%s", "the repository keeps its references in a form that cannot be read here");
        }
    }
    x51FreeText(&text);
    return 1;
}

int addRepositoryChanges(X51Text *output) {
    Repository repository = { .problem = &(X51Text){ 0 } };
    Items head = { NULL, 0 }, index = { NULL, 0 };
    Identifier commit;
    Change *changes = NULL;
    int changeCount = 0;
    if (!findRepository(&repository)) return 0;
    if (!repository.problem->length) {
        readPacks(&repository);
        const int hasHead = readHead(&repository, &commit);
        int isGood = !repository.problem->length && (!hasHead || readCommit(&repository, &commit, &head)) && readIndex(&repository, &index);
        if (isGood) {
            char here[X51_LONGEST_PATH] = "", path[X51_LONGEST_PATH];
            const size_t rootLength = repository.root[1] ? strlen(repository.root) : 0;
            const size_t before = output->length;
            Search search = { NULL, 0, &index, NULL, 0 };
            changes = findChanges(&repository, &head, &index, &changeCount);
            makeAbsolute("~/.config/git/ignore", path);
            addRules(&search, "", path);
            if (join(path, repository.common, "info/exclude")) addRules(&search, "", path);
            searchFolder(&search, repository.root, "", 0);
            dropRules(&search, 0);
            free(search.rules);
            if (search.foundCount) qsort(search.found, (size_t)search.foundCount, sizeof *search.found, compareNames);
            if (getcwd(here, sizeof here - 1) && here[rootLength] == '/') { memmove(here, here + rootLength + 1, strlen(here + rootLength + 1) + 1); if (*here) strcat(here, "/"); } else *here = 0;
            for (int number = 0; number < changeCount; number++) addStatusOf(output, &changes[number], here);
            for (int number = 0; number < search.foundCount; number++) { addStatus(output, '?', '?', search.found[number], here); free(search.found[number]); }
            free(search.found);
            if (output->length == before) x51AddText(output, "no changes in the git working tree\n");
            // Against the last commit, or before the first one against what was added.
            X51Text differences = { 0 };
            for (int number = 0; number < changeCount && !tend(); number++) {
                const Change *change = &changes[number];
                const Item *old = hasHead ? change->old : change->added && !change->added->isIntended ? change->added : NULL;
                const uint32_t oldMode = old ? old->mode : 0, mode = change->added && change->isThere ? change->mode : 0;
                if (change->stages) { x51AddText(&differences, "* Unmerged path "); addPath(&differences, "", change->path, 0); x51AddText(&differences, "\n"); }
                if ((!oldMode && !mode) || oldMode == KIND_MODULE || mode == KIND_MODULE || (oldMode == mode && isSameIdentifier(&old->identifier, &change->identifier))) continue;
                addDifferenceOf(&repository, &differences, change->path, oldMode, old ? &old->identifier : NULL, mode, &change->identifier);
            }
            const char *place = x51TextOf(&differences);
            int lineCount = 0, more = 0;
            for (; *place && lineCount < MOST_LINES; lineCount++) { place += strcspn(place, "\n"); place += *place == '\n'; }
            for (const char *rest = place; *rest; more++) { rest += strcspn(rest, "\n"); rest += *rest == '\n'; }
            if (differences.length) x51AddText(output, "\n");
            for (const char *byte = x51TextOf(&differences); byte < place; byte++) x51AddBytes(output, ((unsigned char)*byte < ' ' && *byte != '\n' && *byte != '\t') || *byte == 127 ? "?" : byte, 1);  // nothing in it may steer the terminal
            if (more) x51AddFormat(output, "… %d more lines\n", more);
            x51FreeText(&differences);
        }
    }
    if (wasInterrupted) x51AddText(output, "interrupted: this is not all\n");
    else if (repository.problem->length) x51AddFormat(output, "git: %s\n", repository.problem->bytes);
    free(changes);
    freeItems(&head);
    freeItems(&index);
    while (repository.packCount) x51FreeText(&repository.packs[--repository.packCount].index);
    free(repository.packs);
    x51FreeText(repository.problem);
    return 1;
}
