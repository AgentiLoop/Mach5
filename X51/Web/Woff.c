// Fonts as they come over the web: WOFF, whose tables are packed one by one, and WOFF2, where all of
// them are packed together with Brotli (RFC 7932) and the outlines are written in fewer bytes.
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "Bitmap.h"
#include "Fonts.h"
#include "BrotliWords.h"

#define LARGEST_FONT 40000000u

// MARK: - Brotli

#define WORDS_SIZE 122784
static const uint8_t *words(void) {
    static uint8_t *known;
    static int isLost;
    if (known || isLost) return known;
    char path[600];
    snprintf(path, sizeof path, "%.500s/WebWords", fontFolder());
    int file = open(path, O_RDONLY | O_CLOEXEC);
    known = malloc(WORDS_SIZE);
    size_t done = 0;
    for (ssize_t count; file >= 0 && known && done < WORDS_SIZE && (count = read(file, known + done, WORDS_SIZE - done)) > 0;) done += (size_t)count;
    if (file >= 0) close(file);
    if (done < WORDS_SIZE) { free(known); known = NULL; isLost = 1; }
    return known;
}

typedef struct { PrefixCode code; uint16_t symbols[1]; } Tree;      // with as many symbols as its alphabet has
typedef struct { uint8_t *bytes; size_t each; int count; } Trees;
static Tree *treeAt(const Trees *trees, unsigned index) { return (Tree *)(void *)(trees->bytes + (index < (unsigned)trees->count ? index : 0) * trees->each); }

static int readTree(BitReader *in, Tree *tree, int alphabet) {
    uint8_t lengths[1200];
    int skipped = (int)takeBits(in, 2);
    if (alphabet > (int)sizeof lengths) return 0;
    memset(lengths, 0, (size_t)alphabet);
    if (skipped == 1) {
        int count = (int)takeBits(in, 2) + 1, bits = 0, symbols[4];
        while (1 << bits < alphabet) bits++;
        for (int index = 0; index < count; index++) if ((symbols[index] = (int)takeBits(in, bits)) >= alphabet) return 0;
        for (int index = 0; index < count; index++) for (int other = 0; other < index; other++) if (symbols[index] == symbols[other]) return 0;
        static const uint8_t shapes[5][4] = { { 1 }, { 1, 1 }, { 1, 2, 2 }, { 2, 2, 2, 2 }, { 1, 2, 3, 3 } };
        int shape = count < 4 ? count - 1 : 3 + (int)takeBits(in, 1);
        for (int index = 0; index < count; index++) lengths[symbols[index]] = shapes[shape][index];
        return makeCode(&tree->code, lengths, alphabet, tree->symbols, 0);
    }
    static const uint8_t order[18] = { 1, 2, 3, 4, 0, 5, 17, 6, 16, 7, 8, 9, 10, 11, 12, 13, 14, 15 };
    uint8_t small[18] = { 0 };
    uint16_t smallSymbols[18];
    PrefixCode code;
    int space = 32;
    for (int index = skipped; index < 18 && space > 0; index++) {
        int length;
        if (!takeBits(in, 1)) length = takeBits(in, 1) ? 3 : 0;
        else if (!takeBits(in, 1)) length = 4;
        else length = !takeBits(in, 1) ? 2 : takeBits(in, 1) ? 5 : 1;
        small[order[index]] = (uint8_t)length;
        if (length) space -= 32 >> length;
    }
    if (!makeCode(&code, small, 18, smallSymbols, 0)) return 0;
    int before = 8, repeats = 0, last = 0;
    space = 32768;
    for (int symbol = 0; symbol < alphabet && space > 0;) {
        int length = takeSymbol(in, &code);
        if (length < 0 || in->missing > 4) return 0;
        if (length < 16) {
            lengths[symbol++] = (uint8_t)length;
            repeats = 0;
            if (length) { before = length; space -= 32768 >> length; }
            continue;
        }
        int bits = length - 14, old = length == last && repeats ? repeats : 0;      // one after another they count for more
        if (!old) repeats = 0;
        repeats = (old ? (old - 2) << bits : 0) + (int)takeBits(in, bits) + 3;
        last = length;
        for (int more = repeats - old; more > 0; more--) {
            if (symbol >= alphabet) return 0;
            lengths[symbol++] = (uint8_t)(length == 16 ? before : 0);
            if (length == 16) space -= 32768 >> before;
        }
    }
    return space == 0 && makeCode(&tree->code, lengths, alphabet, tree->symbols, 0);
}

static int readTrees(BitReader *in, Trees *trees, int count, int alphabet) {
    trees->each = (sizeof(Tree) + (size_t)alphabet * 2 + 7) & ~(size_t)7;
    trees->count = count;
    trees->bytes = malloc(trees->each * (size_t)count);
    if (!trees->bytes) return 0;
    for (int index = 0; index < count; index++) if (!readTree(in, treeAt(trees, (unsigned)index), alphabet)) return 0;
    return 1;
}

static int smallNumber(BitReader *in) { // 1 to 256
    if (!takeBits(in, 1)) return 1;
    int bits = (int)takeBits(in, 3);
    return (1 << bits) + (int)takeBits(in, bits) + 1;
}

// What a run of literals, commands or distances belongs to, which changes along the way.
typedef struct { int kinds, kind, before; uint32_t left; Trees choice, length; } Blocks;
static uint32_t blockLength(BitReader *in, Blocks *blocks) {
    static const uint16_t starts[26] = { 1, 5, 9, 13, 17, 25, 33, 41, 49, 65, 81, 97, 113, 145, 177, 209, 241, 305, 369, 497, 753, 1265, 2289, 4337, 8433, 16625 };
    static const uint8_t bits[26] = { 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 8, 9, 10, 11, 12, 13, 24 };
    int symbol = takeSymbol(in, &treeAt(&blocks->length, 0)->code);
    return symbol < 0 || symbol > 25 ? 1 : starts[symbol] + takeBits(in, bits[symbol]);
}
static int beginBlocks(BitReader *in, Blocks *blocks) {
    blocks->kinds = smallNumber(in);
    blocks->kind = 0;
    blocks->before = 1;
    blocks->left = 0xFFFFFFFF;
    if (blocks->kinds < 2) return 1;
    if (!readTrees(in, &blocks->choice, 1, blocks->kinds + 2) || !readTrees(in, &blocks->length, 1, 26)) return 0;
    blocks->left = blockLength(in, blocks);
    return 1;
}
static void nextBlock(BitReader *in, Blocks *blocks) {
    int symbol = takeSymbol(in, &treeAt(&blocks->choice, 0)->code), kind = symbol <= 0 ? blocks->before : symbol == 1 ? (blocks->kind + 1) % blocks->kinds : symbol - 2;
    blocks->before = blocks->kind;
    blocks->kind = kind < blocks->kinds ? kind : 0;
    blocks->left = blockLength(in, blocks);
}

static int readChoices(BitReader *in, uint8_t *map, int size, int *trees) { // which tree is for what
    *trees = smallNumber(in);
    memset(map, 0, (size_t)size);
    if (*trees < 2) return 1;
    int runs = takeBits(in, 1) ? (int)takeBits(in, 4) + 1 : 0, isGood = 1;
    Trees code = { NULL, 0, 0 };
    if (!readTrees(in, &code, 1, *trees + runs)) { free(code.bytes); return 0; }
    for (int index = 0; index < size && isGood;) {
        int symbol = takeSymbol(in, &treeAt(&code, 0)->code);
        if (symbol < 0 || in->missing > 4) isGood = 0;
        else if (symbol && symbol <= runs) index += (1 << symbol) + (int)takeBits(in, symbol);
        else { map[index++] = (uint8_t)(symbol ? symbol - runs : 0); }
    }
    free(code.bytes);
    if (takeBits(in, 1)) { // numbers of places in a list where the last one goes to the front
        uint8_t list[256];
        for (int index = 0; index < 256; index++) list[index] = (uint8_t)index;
        for (int index = 0; index < size; index++) { uint8_t place = map[index], value = list[place]; map[index] = value; memmove(list + 1, list, place); list[0] = value; }
    }
    return isGood;
}

static unsigned contextOf(int mode, unsigned last, unsigned before) {
    static const uint8_t ascii[128] = {
        0, 0, 0, 0, 0, 0, 0, 0, 0, 4, 4, 0, 0, 4, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 8, 12, 16, 12, 12, 20, 12, 16, 24, 28, 12, 12, 32, 12, 36, 12,
        44, 44, 44, 44, 44, 44, 44, 44, 44, 44, 32, 32, 24, 40, 28, 12, 12, 48, 52, 52, 52, 48, 52, 52, 52, 48, 52, 52, 52, 52, 52, 48, 52, 52, 52, 52, 52, 48, 52, 52, 52, 52, 52, 24, 12, 28, 12, 12,
        12, 56, 60, 60, 60, 56, 60, 60, 60, 56, 60, 60, 60, 60, 60, 56, 60, 60, 60, 60, 60, 56, 60, 60, 60, 60, 60, 24, 12, 28, 12, 0
    };
    #define KIND(letter) ((letter) <= 32 || (letter) == 127 || ((letter) >= 128 && (letter) < 224) ? 0u : (letter) >= 'a' && (letter) <= 'z' ? 3u : ((letter) >= '0' && (letter) <= '9') || ((letter) >= 'A' && (letter) <= 'Z') || (letter) >= 224 ? 2u : 1u)
    #define SIZE(value) ((value) == 0 ? 0u : (value) < 16 ? 1u : (value) < 64 ? 2u : (value) < 128 ? 3u : (value) < 192 ? 4u : (value) < 240 ? 5u : (value) < 255 ? 6u : 7u)
    if (mode == 0) return last & 63;
    if (mode == 1) return last >> 2;
    if (mode == 2) return (last < 128 ? ascii[last] : (last & 1) + (last >= 192 ? 2 : 0)) | KIND(before);
    return SIZE(last) << 3 | SIZE(before);
    #undef KIND
    #undef SIZE
}

static size_t addWord(uint8_t *to, size_t room, uint32_t number, unsigned length) {
    static const uint8_t bits[25] = { 0, 0, 0, 0, 10, 10, 11, 11, 10, 10, 10, 10, 10, 9, 9, 8, 7, 7, 8, 7, 7, 6, 6, 5, 5 };
    const uint8_t *all = words();
    if (length < 4 || length > 24 || !all) return 0;
    size_t start = 0, count = 0;
    for (unsigned shorter = 4; shorter < length; shorter++) start += (size_t)shorter << bits[shorter];
    uint32_t index = number & ((1u << bits[length]) - 1), change = number >> bits[length];
    if (change >= 121) return 0;
    uint8_t word[24];
    memcpy(word, all + start + index * length, length);
    unsigned kind = wordChanges[change].change, from = kind > 10 && kind < 20 ? kind - 10 : 0, until = kind < 10 ? length - (kind < length ? kind : length) : length;
    if (kind >= 20) for (unsigned at = 0; at < length;) {
        if (word[at] < 0xC0) { if (word[at] >= 'a' && word[at] <= 'z') word[at] ^= 32; at++; }
        else if (word[at] < 0xE0) { if (at + 1 < length) word[at + 1] ^= 32; at += 2; }
        else { if (at + 2 < length) word[at + 2] ^= 5; at += 3; }
        if (kind == 20) break;
    }
    #define PUT(byte) if (count < room) to[count++] = (uint8_t)(byte)
    for (const char *at = wordChanges[change].before; *at; at++) PUT(*at);
    for (unsigned at = from; at < until; at++) PUT(word[at]);
    for (const char *at = wordChanges[change].after; *at; at++) PUT(*at);
    #undef PUT
    return count;
}

// What comes piece by piece, and is given on as soon as there is any: only one at a time.
static struct { PieceSource *source; PieceSink *sink; void *context; uint8_t *const *memory; size_t done, given; int isStopped; uint8_t piece[16384]; } passing;
static int takePiece(BitReader *reader) {
    if (passing.done > passing.given && !passing.isStopped) { passing.isStopped = passing.sink(passing.context, *passing.memory + passing.given, passing.done - passing.given); passing.given = passing.done; }
    long count = passing.isStopped ? 0 : passing.source(passing.context, passing.piece, sizeof passing.piece);
    if (count <= 0) return 0;
    reader->at = passing.piece;
    reader->end = passing.piece + count;
    return 1;
}

// Into *memory, which has *room; with `most` it is made larger where that is not enough, up to so much. isWhole: whether its end was there.
static size_t unpackInto(const uint8_t *bytes, size_t length, uint8_t **memory, size_t *memoryRoom, size_t most, int *isWhole) {
    uint8_t *to = *memory;
    size_t room = *memoryRoom;
    BitReader reader = { bytes, bytes + length, 0, 0, 0 }, *in = &reader;
    size_t done = 0;
    int windowBits = 16, isLast = 0, isGood = 1;
    unsigned distances[4] = { 4, 11, 15, 16 };       // the last ones, the latest first
    if (takeBits(in, 1)) { int bits = (int)takeBits(in, 3); if (bits) windowBits = 17 + bits; else { bits = (int)takeBits(in, 3); if (bits == 1) return 0; windowBits = bits ? 8 + bits : 17; } }
    size_t window = ((size_t)1 << windowBits) - 16;
    while (!isLast && isGood && in->missing <= 4) {
        passing.done = done;
        isLast = (int)takeBits(in, 1);
        if (isLast && takeBits(in, 1)) break;
        int nibbles = (int)takeBits(in, 2);
        if (nibbles == 3) { // something for others
            takeBits(in, 1);
            int count = (int)takeBits(in, 2);
            uint32_t skipped = count ? takeBits(in, count * 8) + 1 : 0;
            takeBits(in, in->count & 7);
            for (; skipped && in->missing <= 4; skipped--) takeBits(in, 8);
            continue;
        }
        size_t left = (size_t)takeBits(in, (nibbles + 4) * 4) + 1;
        if (left > room - done) {
            size_t more = room + room / 2 > done + left ? room + room / 2 : done + left;
            if (left > most || done > most - left) return done;
            if (more > most) more = most;
            uint8_t *larger = realloc(to, more);
            if (!larger) return done;
            to = *memory = larger;
            room = *memoryRoom = more;
        }
        if (!isLast && takeBits(in, 1)) { // as it is
            takeBits(in, in->count & 7);
            for (; left && in->missing <= 4; left--) to[done++] = (uint8_t)takeBits(in, 8);
            continue;
        }
        Blocks blocks[3];
        Trees letters = { NULL, 0, 0 }, commands = letters, ways = letters;
        uint8_t *letterMap = NULL, *wayMap = NULL, modes[256];
        memset(blocks, 0, sizeof blocks);
        for (int kind = 0; kind < 3 && isGood; kind++) isGood = beginBlocks(in, &blocks[kind]);
        if (isGood) {
            int shift = (int)takeBits(in, 2), direct = (int)takeBits(in, 4) << shift, letterTrees = 1, wayTrees = 1;
            for (int kind = 0; kind < blocks[0].kinds; kind++) modes[kind] = (uint8_t)takeBits(in, 2);
            letterMap = malloc((size_t)blocks[0].kinds * 64 + 65536 * 2);     // a run may go over the end
            wayMap = malloc((size_t)blocks[2].kinds * 4 + 65536 * 2);
            isGood = letterMap && wayMap && readChoices(in, letterMap, blocks[0].kinds * 64, &letterTrees) && readChoices(in, wayMap, blocks[2].kinds * 4, &wayTrees)
                  && readTrees(in, &letters, letterTrees, 256) && readTrees(in, &commands, blocks[1].kinds, 704) && readTrees(in, &ways, wayTrees, 16 + direct + (48 << shift));
            while (isGood && left && in->missing <= 4) {
                static const uint8_t insertRows[11] = { 0, 0, 0, 0, 8, 8, 0, 16, 8, 16, 16 }, copyRows[11] = { 0, 8, 0, 8, 0, 8, 16, 0, 16, 8, 16 };
                static const uint16_t insertStarts[24] = { 0, 1, 2, 3, 4, 5, 6, 8, 10, 14, 18, 26, 34, 50, 66, 98, 130, 194, 322, 578, 1090, 2114, 6210, 22594 }, copyStarts[24] = { 2, 3, 4, 5, 6, 7, 8, 9, 10, 12, 14, 18, 22, 30, 38, 54, 70, 102, 134, 198, 326, 582, 1094, 2118 };
                static const uint8_t insertBits[24] = { 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 12, 14, 24 }, copyBits[24] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 7, 8, 9, 10, 24 };
                passing.done = done;
                if (!blocks[1].left) nextBlock(in, &blocks[1]);
                blocks[1].left--;
                int command = takeSymbol(in, &treeAt(&commands, (unsigned)blocks[1].kind)->code);
                if (command < 0) { isGood = 0; break; }
                int row = command >> 6, insertCode = insertRows[row] + (command >> 3 & 7), copyCode = copyRows[row] + (command & 7);
                size_t inserted = insertStarts[insertCode] + takeBits(in, insertBits[insertCode]), copied = copyStarts[copyCode] + takeBits(in, copyBits[copyCode]);
                if (inserted > left) { isGood = 0; break; }
                left -= inserted;
                for (; inserted; inserted--) {
                    if (!blocks[0].left) nextBlock(in, &blocks[0]);
                    blocks[0].left--;
                    unsigned context = contextOf(modes[blocks[0].kind], done > 0 ? to[done - 1] : 0, done > 1 ? to[done - 2] : 0);
                    int letter = takeSymbol(in, &treeAt(&letters, letterMap[(unsigned)blocks[0].kind * 64 + context])->code);
                    if (letter < 0 || in->missing > 4) { isGood = 0; break; }
                    to[done++] = (uint8_t)letter;
                }
                if (!isGood || !left) break;
                size_t distance;
                int way = 0;
                if (row >= 2) {
                    if (!blocks[2].left) nextBlock(in, &blocks[2]);
                    blocks[2].left--;
                    way = takeSymbol(in, &treeAt(&ways, wayMap[(unsigned)blocks[2].kind * 4 + (copied > 4 ? 3 : (unsigned)copied - 2)])->code);
                    if (way < 0) { isGood = 0; break; }
                }
                if (way < 16) {
                    static const int8_t changes[16] = { 0, 0, 0, 0, -1, 1, -2, 2, -3, 3, -1, 1, -2, 2, -3, 3 };
                    int64_t near = (int64_t)distances[way < 4 ? way : way >= 10] + changes[way];
                    if (near <= 0) { isGood = 0; break; }
                    distance = (size_t)near;
                } else if (way < 16 + direct) distance = (size_t)way - 15;
                else {
                    unsigned code = (unsigned)(way - direct - 16), high = code >> shift, bits = 1 + (code >> (shift + 1)), more = ((2 + (high & 1)) << bits) - 4;
                    distance = ((size_t)(more + takeBits(in, (int)bits)) << shift) + (code & ((1u << shift) - 1)) + (unsigned)direct + 1;
                }
                size_t farthest = done < window ? done : window;
                if (distance > farthest) {
                    size_t count = addWord(to + done, left, (uint32_t)(distance - farthest - 1), (unsigned)copied);
                    if (!count) { isGood = 0; break; }
                    done += count;
                    left -= count;
                } else {
                    if (way) { memmove(distances + 1, distances, sizeof distances - sizeof *distances); distances[0] = (unsigned)distance; }
                    if (copied > left) { isGood = 0; break; }
                    left -= copied;
                    for (; copied; copied--, done++) to[done] = to[done - distance];
                }
            }
            if (left) isGood = 0;
        }
        for (int kind = 0; kind < 3; kind++) { free(blocks[kind].choice.bytes); free(blocks[kind].length.bytes); }
        free(letters.bytes); free(commands.bytes); free(ways.bytes);
        free(letterMap); free(wayMap);
    }
    *isWhole = isGood && isLast && in->missing * 8 <= in->count;       // it reads ahead, but none of what was not there has been used
    return isGood ? done : 0;
}

size_t unpackBrotli(const uint8_t *bytes, size_t length, uint8_t *to, size_t room) {
    int isWhole;
    return unpackInto(bytes, length, &to, &room, 0, &isWhole);
}

uint8_t *unpackAllBrotli(const uint8_t *bytes, size_t length, size_t most, size_t *unpacked) {
    size_t room = length < most / 4 ? length * 4 + 64 : most;
    uint8_t *to = malloc(room);
    int isWhole = 0;
    *unpacked = to ? unpackInto(bytes, length, &to, &room, most, &isWhole) : 0;
    if (!isWhole) { free(to); to = NULL; }
    return to;
}

int passBrotliOn(PieceSource *source, PieceSink *sink, void *context, size_t most) {
    size_t room = 65536;
    uint8_t *to = malloc(room);
    int isWhole = 0;
    if (!to) return 0;
    passing.source = source; passing.sink = sink; passing.context = context; passing.memory = &to;
    passing.done = passing.given = 0;
    passing.isStopped = 0;
    moreBits = takePiece;
    size_t length = unpackInto(passing.piece, 0, &to, &room, most, &isWhole);
    moreBits = NULL;
    if (length > passing.given && !passing.isStopped) sink(context, to + passing.given, length - passing.given);
    free(to);
    return isWhole;
}

int knowsBrotliWords(void) { return words() != NULL; }

// MARK: - Writing an ordinary font

typedef struct { uint8_t *bytes; size_t length, room; } Writer;
static int hasRoom(Writer *writer, size_t more) {
    if (writer->length + more <= writer->room) return 1;
    size_t room = (writer->length + more) * 2;
    uint8_t *larger = room <= LARGEST_FONT * 2u ? realloc(writer->bytes, room) : NULL;
    if (!larger) return 0;
    writer->bytes = larger;
    writer->room = room;
    return 1;
}
static void put(Writer *writer, uint32_t value, int count) { if (hasRoom(writer, (size_t)count)) while (count--) writer->bytes[writer->length++] = (uint8_t)(value >> count * 8); }
static void putBytes(Writer *writer, const uint8_t *bytes, size_t length) { if (length && hasRoom(writer, length)) { memcpy(writer->bytes + writer->length, bytes, length); writer->length += length; } }

typedef struct { uint32_t tag; Table table; uint8_t *owned; } Piece;

static uint8_t *joinPieces(uint32_t kind, Piece *pieces, int count, size_t *length) {
    Writer out = { NULL, 0, 0 };
    size_t at = 12 + (size_t)count * 16;
    put(&out, kind, 4); put(&out, (uint32_t)count, 2); put(&out, 0, 4); put(&out, 0, 2);
    for (int index = 0; index < count; index++) {
        put(&out, pieces[index].tag, 4); put(&out, 0, 4); put(&out, (uint32_t)at, 4); put(&out, (uint32_t)pieces[index].table.length, 4);
        at += (pieces[index].table.length + 3) & ~(size_t)3;
    }
    for (int index = 0; index < count; index++) { putBytes(&out, pieces[index].table.data, pieces[index].table.length); while (out.length & 3) put(&out, 0, 1); }
    if (out.length != at) { free(out.bytes); return NULL; }
    *length = out.length;
    return out.bytes;
}

// MARK: - WOFF

static uint8_t *unpackFirst(Table all, size_t *length) {
    Piece pieces[64];
    int count = (int)wordAt(all, 12), kept = 0, isGood = 1;
    size_t whole = 0;
    if (count > 64) return NULL;
    for (int index = 0; index < count && isGood; index++) {
        size_t at = 44 + (size_t)index * 20, start = longAt(all, at + 4), packed = longAt(all, at + 8), size = longAt(all, at + 12);
        if (start > all.length || packed > all.length - start || size > LARGEST_FONT || (whole += size) > LARGEST_FONT) { isGood = 0; break; }
        Piece *piece = &pieces[kept++];
        *piece = (Piece){ longAt(all, at), { all.data + start, size }, NULL };
        if (packed >= size) { piece->table.length = packed; continue; }
        piece->owned = calloc(size ? size : 1, 1);
        piece->table.data = piece->owned;
        isGood = piece->owned && unpackBytes(all.data + start, packed, piece->owned, size) == size;
    }
    uint8_t *font = isGood ? joinPieces(longAt(all, 4), pieces, kept, length) : NULL;
    for (int index = 0; index < kept; index++) free(pieces[index].owned);
    return font;
}

// MARK: - WOFF2

static uint32_t longNumber(Table table, size_t *at) { // seven bits in each byte
    uint32_t value = 0;
    for (int count = 0; count < 5; count++) { unsigned byte = byteAt(table, (*at)++); value = value << 7 | (byte & 127); if (!(byte & 128)) break; }
    return value;
}
static unsigned shortNumber(Table table, size_t *at) {
    unsigned byte = byteAt(table, (*at)++);
    if (byte == 253) { *at += 2; return wordAt(table, *at - 2); }
    return byte < 253 ? byte : byte == 255 ? byteAt(table, (*at)++) + 253 : byteAt(table, (*at)++) + 506;
}
static uint32_t knownTag(unsigned number) {
    static const char tags[] = "cmapheadhheahmtxmaxpnameOS/2postcvt fpgmglyflocaprepCFF VORGEBDTEBLCgasphdmxkernLTSHPCLTVDMXvheavmtxBASEGDEFGPOSGSUBEBSCJSTFMATHCBDTCBLCCOLRCPALSVG sbixacntavarbdatblocbslncvarfdscfeatfmtxfvargvarhstyjustlcarmortmorxopbdproptrakZapfSilfGlatGlocFeatSill";
    return (uint32_t)(uint8_t)tags[number * 4] << 24 | (uint32_t)(uint8_t)tags[number * 4 + 1] << 16 | (uint32_t)(uint8_t)tags[number * 4 + 2] << 8 | (uint8_t)tags[number * 4 + 3];
}
#define TAG_GLYF 0x676C7966u
#define TAG_LOCA 0x6C6F6361u
#define TAG_HEAD 0x68656164u
#define TAG_HHEA 0x68686561u
#define TAG_HMTX 0x686D7478u

static void nextPoint(unsigned flag, Table data, size_t *at, int *dx, int *dy) { // two numbers in one to four bytes
    #define SIGNED(bit, value) ((flag & (bit)) ? (int)(value) : -(int)(value))
    unsigned one = byteAt(data, *at), two = byteAt(data, *at + 1), three = byteAt(data, *at + 2);
    flag &= 127;
    if (flag < 10) { *dx = 0; *dy = SIGNED(1, ((flag & 14) << 7) + one); *at += 1; }
    else if (flag < 20) { *dx = SIGNED(1, (((flag - 10) & 14) << 7) + one); *dy = 0; *at += 1; }
    else if (flag < 84) { unsigned rest = flag - 20; *dx = SIGNED(1, 1 + (rest & 0x30) + (one >> 4)); *dy = SIGNED(2, 1 + ((rest & 0x0C) << 2) + (one & 15)); *at += 1; }
    else if (flag < 120) { unsigned rest = flag - 84; *dx = SIGNED(1, 1 + ((rest / 12) << 8) + one); *dy = SIGNED(2, 1 + (((rest % 12) >> 2) << 8) + two); *at += 2; }
    else if (flag < 124) { *dx = SIGNED(1, (one << 4) + (two >> 4)); *dy = SIGNED(2, ((two & 15) << 8) + three); *at += 3; }
    else { *dx = SIGNED(1, (one << 8) + two); *dy = SIGNED(2, (three << 8) + byteAt(data, *at + 3)); *at += 4; }
    #undef SIGNED
}

static int unfoldGlyphs(Table all, Writer *glyphs, Writer *places, int16_t **leftmost, int *glyphCount) {
    int count = (int)wordAt(all, 4);
    Table streams[7];
    size_t start = 36, ats[7] = { 0 };
    for (int index = 0; index < 7; index++) { // runs, points, flags, coordinates, parts, boxes, hints
        size_t size = longAt(all, 8 + (size_t)index * 4);
        if (size > all.length || start > all.length - size) return 0;
        streams[index] = (Table){ all.data + start, size };
        start += size;
    }
    size_t boxes = (size_t)((count + 31) >> 5) * 4;
    *glyphCount = count;
    *leftmost = calloc((size_t)count + 1, sizeof **leftmost);
    if (!*leftmost) return 0;
    for (int glyph = 0; glyph < count; glyph++) {
        int runs = signedAt(streams[0], ats[0]), hasBox = byteAt(streams[5], (size_t)glyph >> 3) >> (7 - (glyph & 7)) & 1, box[4] = { 0, 0, 0, 0 };
        ats[0] += 2;
        put(places, (uint32_t)glyphs->length, 4);
        if (hasBox) { for (int side = 0; side < 4; side++) box[side] = signedAt(streams[5], boxes + ats[5] + (size_t)side * 2); ats[5] += 8; }
        if (!runs) continue;
        if (glyphs->length > LARGEST_FONT) return 0;
        if (runs < 0) {
            Table parts = streams[4];
            size_t from = ats[4];
            unsigned flags = 32, hasHints = 0;
            while (flags & 32 && ats[4] < parts.length) { flags = wordAt(parts, ats[4]); hasHints |= flags & 256; ats[4] += 4 + (flags & 1 ? 4u : 2u) + (flags & 8 ? 2u : flags & 64 ? 4u : flags & 128 ? 8u : 0u); }
            if (ats[4] > parts.length) return 0;
            put(glyphs, 0xFFFF, 2);
            for (int side = 0; side < 4; side++) put(glyphs, (uint32_t)box[side], 2);
            putBytes(glyphs, parts.data + from, ats[4] - from);
            if (hasHints) { unsigned hints = shortNumber(streams[3], &ats[3]); put(glyphs, hints, 2); if (ats[6] + hints > streams[6].length) return 0; putBytes(glyphs, streams[6].data + ats[6], hints); ats[6] += hints; }
        } else {
            unsigned total = 0;
            size_t head = glyphs->length;
            put(glyphs, (uint32_t)runs, 2);
            put(glyphs, 0, 4); put(glyphs, 0, 4);
            for (int run = 0; run < runs; run++) { total += shortNumber(streams[1], &ats[1]); put(glyphs, total - 1, 2); }
            put(glyphs, 0, 2);
            if (total > 65535 || ats[2] + total > streams[2].length) return 0;
            const uint8_t *flags = streams[2].data + ats[2];
            for (unsigned point = 0; point < total; point++) put(glyphs, !(flags[point] >> 7), 1);
            int least[2] = { 32767, 32767 }, most[2] = { -32768, -32768 };
            size_t across = glyphs->length;
            if (!hasRoom(glyphs, total * 4)) return 0;
            glyphs->length += total * 4;
            for (unsigned point = 0, x = 0, y = 0; point < total; point++) {
                int step[2];
                nextPoint(flags[point], streams[3], &ats[3], &step[0], &step[1]);
                x += (unsigned)step[0]; y += (unsigned)step[1];
                for (int axis = 0; axis < 2; axis++) {
                    int value = (int)(axis ? y : x);
                    uint8_t *to = glyphs->bytes + across + (axis ? total * 2 : 0) + point * 2;
                    to[0] = (uint8_t)(step[axis] >> 8); to[1] = (uint8_t)step[axis];
                    if (value < least[axis]) least[axis] = value;
                    if (value > most[axis]) most[axis] = value;
                }
            }
            ats[2] += total;
            unsigned hints = shortNumber(streams[3], &ats[3]);
            ats[6] += hints;            // nobody here follows them
            if (!hasBox && total) { box[0] = least[0]; box[1] = least[1]; box[2] = most[0]; box[3] = most[1]; }
            if (glyphs->length >= head + 10) for (int side = 0; side < 4; side++) { glyphs->bytes[head + 2 + (size_t)side * 2] = (uint8_t)(box[side] >> 8); glyphs->bytes[head + 3 + (size_t)side * 2] = (uint8_t)box[side]; }
        }
        while (glyphs->length & 3) put(glyphs, 0, 1);
        (*leftmost)[glyph] = (int16_t)box[0];
    }
    put(places, (uint32_t)glyphs->length, 4);
    return 1;
}

static uint8_t *unpackSecond(Table all, size_t *length) {
    typedef struct { uint32_t tag, size, packed; int isFolded; } Known;
    Known known[64];
    Piece pieces[64];
    int count = (int)wordAt(all, 12), kept = 0, glyphCount = 0, isGood = 1;
    size_t at = 48, whole = 0;
    if (count > 64 || longAt(all, 4) == 0x74746366) return NULL;
    for (int index = 0; index < count; index++) {
        unsigned flags = byteAt(all, at++);
        known[index].tag = (flags & 63) == 63 ? longAt(all, at) : knownTag(flags & 63);
        if ((flags & 63) == 63) at += 4;
        known[index].size = known[index].packed = longNumber(all, &at);
        int isOutline = known[index].tag == TAG_GLYF || known[index].tag == TAG_LOCA;
        known[index].isFolded = isOutline ? flags >> 6 != 3 : flags >> 6 != 0;
        if (known[index].isFolded) known[index].packed = longNumber(all, &at);
        if (known[index].packed > LARGEST_FONT || (whole += known[index].packed) > LARGEST_FONT) return NULL;
    }
    size_t packed = longAt(all, 20);
    if (at > all.length || packed > all.length - at) return NULL;
    uint8_t *bytes = malloc(whole ? whole : 1);
    int16_t *leftmost = NULL;
    Writer glyphs = { NULL, 0, 0 }, places = glyphs, widths = glyphs;
    uint8_t head[54];
    if (!bytes || unpackBrotli(all.data + at, packed, bytes, whole) != whole) { free(bytes); return NULL; }
    Table folded = { NULL, 0 }, across = { NULL, 0 };
    int foldedPiece = -1;
    size_t from = 0;
    for (int index = 0; index < count && isGood; index++) {
        Table table = { bytes + from, known[index].packed };
        from += known[index].packed;
        if (known[index].tag == TAG_HHEA) across = table;
        if (known[index].isFolded && known[index].tag == TAG_LOCA) continue;
        if (known[index].isFolded && known[index].tag == TAG_GLYF) {
            isGood = unfoldGlyphs(table, &glyphs, &places, &leftmost, &glyphCount);
            pieces[kept++] = (Piece){ TAG_GLYF, { glyphs.bytes, glyphs.length }, NULL };
            pieces[kept < 64 ? kept++ : kept - 1] = (Piece){ TAG_LOCA, { places.bytes, places.length }, NULL };
            continue;
        }
        if (known[index].isFolded && known[index].tag == TAG_HMTX) { folded = table; foldedPiece = kept; }
        if (kept < 64) pieces[kept++] = (Piece){ known[index].tag, table, NULL };
    }
    if (foldedPiece >= 0 && isGood) { // left edges that are where the outlines begin are not said
        unsigned flags = byteAt(folded, 0), metrics = wordAt(across, 34);
        size_t advances = 1, lefts = 1 + (size_t)metrics * 2;
        for (int glyph = 0; glyph < glyphCount; glyph++) {
            int hasWidth = (unsigned)glyph < metrics, isKnown = hasWidth ? !(flags & 1) : !(flags & 2);
            if (hasWidth) put(&widths, wordAt(folded, advances + (size_t)glyph * 2), 2);
            put(&widths, isKnown ? wordAt(folded, lefts) : (uint32_t)leftmost[glyph], 2);
            if (isKnown) lefts += 2;
        }
        pieces[foldedPiece].table = (Table){ widths.bytes, widths.length };
    }
    if (places.length) for (int index = 0; index < kept; index++) if (pieces[index].tag == TAG_HEAD && pieces[index].table.length >= 54) { memcpy(head, pieces[index].table.data, 54); head[50] = 0; head[51] = 1; pieces[index].table = (Table){ head, 54 }; }
    uint8_t *font = isGood ? joinPieces(longAt(all, 4), pieces, kept, length) : NULL;
    free(bytes); free(glyphs.bytes); free(places.bytes); free(widths.bytes); free(leftmost);
    return font;
}

uint8_t *unpackFont(const uint8_t *bytes, size_t length, size_t *unpackedLength) {
    Table all = { bytes, length };
    return longAt(all, 0) == 0x774F4646 ? unpackFirst(all, unpackedLength) : longAt(all, 0) == 0x774F4632 ? unpackSecond(all, unpackedLength) : NULL;
}
