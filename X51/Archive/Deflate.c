// Deflate (RFC 1951): bytes become letters and copies of what came shortly before, and these become
// bits, the usual ones few and the rare ones many. Both ways work on a stream, with little memory.
#include <stdlib.h>
#include <string.h>
#include "Archive.h"

#define REACH 32768                 // how far back a copy may lie
#define SHORTEST_COPY 3
#define LONGEST_COPY 258
#define LETTER_COUNT 288            // 0 to 255: the byte; 256: the end of the block; from 257: lengths of copies
#define USED_LETTERS 286
#define END_OF_BLOCK 256
#define DISTANCE_COUNT 32
#define USED_DISTANCES 30
#define LENGTH_COUNT 19             // the alphabet in which the lengths of the codes are written
#define LONGEST_CODE 15

// Of lengths and of distances: where each symbol begins and how many bits follow that say how much further.
static const uint16_t copyBases[29] = { 3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t copyBits[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t distanceBases[USED_DISTANCES] = { 1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t distanceBits[USED_DISTANCES] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };
static const uint8_t lengthOrder[LENGTH_COUNT] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };

static void fillUsualLengths(uint8_t letters[LETTER_COUNT], uint8_t distances[DISTANCE_COUNT]) {
    memset(letters, 8, 144);
    memset(letters + 144, 9, 112);
    memset(letters + 256, 7, 24);
    memset(letters + 280, 8, 8);
    memset(distances, 5, DISTANCE_COUNT);
}

uint32_t archiveChecksum(uint32_t before, const uint8_t *bytes, size_t byteCount) {
    static uint32_t tables[4][256];     // of a byte with none to three bytes after it: four go at once
    static int isReady;
    if (!isReady) {
        for (uint32_t entry = 0; entry < 256; entry++) {
            uint32_t value = entry;
            for (int bit = 0; bit < 8; bit++) value = value & 1 ? value >> 1 ^ 0xEDB88320u : value >> 1;
            tables[0][entry] = value;
        }
        for (int table = 1; table < 4; table++) for (int entry = 0; entry < 256; entry++) tables[table][entry] = tables[table - 1][entry] >> 8 ^ tables[0][tables[table - 1][entry] & 255];
        isReady = 1;
    }
    uint32_t sum = ~before;
    for (; byteCount >= 4; byteCount -= 4, bytes += 4) {
        sum ^= (uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16 | (uint32_t)bytes[3] << 24;
        sum = tables[3][sum & 255] ^ tables[2][sum >> 8 & 255] ^ tables[1][sum >> 16 & 255] ^ tables[0][sum >> 24];
    }
    while (byteCount--) sum = sum >> 8 ^ tables[0][(sum ^ *bytes++) & 255];
    return ~sum;
}

static uint32_t turnedAround(uint32_t bits, int count) { uint32_t turned = 0; while (count--) { turned = turned << 1 | (bits & 1); bits >>= 1; } return turned; }

// The first code of each length: codes of one length follow each other, after those that are shorter. How much of all
// there could be is left over, in codes of the longest length; less than 0: there are too many.
static int findFirstCodes(const uint8_t *lengths, int count, uint32_t first[LONGEST_CODE + 2]) {
    int counts[LONGEST_CODE + 1] = { 0 }, left = 1 << LONGEST_CODE;
    for (int symbol = 0; symbol < count; symbol++) counts[lengths[symbol]]++;
    first[0] = first[1] = 0;
    for (int length = 1; length <= LONGEST_CODE; length++) {
        left -= counts[length] << (LONGEST_CODE - length);
        first[length + 1] = (first[length] + (uint32_t)counts[length]) << 1;
    }
    return left;
}

// MARK: - Unpacking

#define QUICK_BITS 10
#define INPUT_BYTES 16384

// Codes of up to QUICK_BITS are looked up at once by the bits that come next. The table's entry for longer ones is 0,
// and they are found by their length: they are numbers in a row there.
typedef struct {
    uint16_t quick[1 << QUICK_BITS];            // symbol << 4 | length
    uint16_t symbols[LETTER_COUNT];             // by length, then by number
    uint32_t firstCodes[LONGEST_CODE + 2];
    uint16_t counts[LONGEST_CODE + 1], places[LONGEST_CODE + 1];
} Decoder;

typedef struct {
    ByteSource source;
    ByteSink sink;
    void *sourceContext, *sinkContext;
    uint64_t bits;
    int bitCount, missingBits;                  // missingBits: how many of them are only there because the input has ended
    int problem, isEarly;                       // isEarly: what is ready is handed on before the source is asked, which may have to wait
    size_t inputPlace, inputCount;
    uint32_t windowPlace, handedOn;             // in the window
    int isWindowFull;                           // once around: everything within reach is there
    uint8_t input[INPUT_BYTES], window[REACH * 2];
    Decoder letters, distances;
} Unpacker;

static void handOn(Unpacker *unpacker);
static void needBits(Unpacker *unpacker, int count) {
    while (unpacker->bitCount < count) {
        uint64_t byte = 0;
        if (unpacker->inputPlace == unpacker->inputCount && !unpacker->missingBits) {
            if (unpacker->isEarly) handOn(unpacker);
            long got = unpacker->source(unpacker->sourceContext, unpacker->input, INPUT_BYTES);
            if (got < 0 && !unpacker->problem) unpacker->problem = ArchiveFailedToRead;
            unpacker->inputPlace = 0;
            unpacker->inputCount = got > 0 ? (size_t)got : 0;
        }
        if (unpacker->inputPlace < unpacker->inputCount) byte = unpacker->input[unpacker->inputPlace++]; else unpacker->missingBits += 8;
        unpacker->bits |= byte << unpacker->bitCount;
        unpacker->bitCount += 8;
    }
}
static void dropBits(Unpacker *unpacker, int count) {
    unpacker->bits >>= count;
    unpacker->bitCount -= count;
    if (unpacker->bitCount < unpacker->missingBits && !unpacker->problem) unpacker->problem = ArchiveIsDamaged;     // it goes on beyond its end
}
static uint32_t takeBits(Unpacker *unpacker, int count) {
    needBits(unpacker, count);
    uint32_t value = (uint32_t)(unpacker->bits & (((uint64_t)1 << count) - 1));
    dropBits(unpacker, count);
    return value;
}

// Whether the lengths make a code that every row of bits is one of, or a single symbol's, which has nothing to be told from.
static int makeDecoder(Decoder *decoder, const uint8_t *lengths, int count) {
    int left = findFirstCodes(lengths, count, decoder->firstCodes), used = 0;
    uint16_t place = 0, next[LONGEST_CODE + 1];
    memset(decoder->quick, 0, sizeof decoder->quick);
    memset(decoder->counts, 0, sizeof decoder->counts);
    for (int symbol = 0; symbol < count; symbol++) if (lengths[symbol]) { decoder->counts[lengths[symbol]]++; used++; }
    if (left < 0 || (left > 0 && (used > 1 || (used == 1 && !decoder->counts[1])))) return 0;
    for (int length = 1; length <= LONGEST_CODE; length++) { decoder->places[length] = next[length] = place; place = (uint16_t)(place + decoder->counts[length]); }
    for (int symbol = 0; symbol < count; symbol++) {
        int length = lengths[symbol];
        if (!length) continue;
        uint32_t code = decoder->firstCodes[length] + (uint32_t)(next[length] - decoder->places[length]);
        decoder->symbols[next[length]++] = (uint16_t)symbol;
        if (length > QUICK_BITS) continue;
        for (uint32_t bits = turnedAround(code, length); bits < 1 << QUICK_BITS; bits += 1u << length) decoder->quick[bits] = (uint16_t)(symbol << 4 | length);
    }
    return 1;
}

static int takeSymbol(Unpacker *unpacker, const Decoder *decoder) {
    needBits(unpacker, LONGEST_CODE);
    uint32_t bits = (uint32_t)unpacker->bits;
    uint16_t entry = decoder->quick[bits & ((1 << QUICK_BITS) - 1)];
    if (entry) { dropBits(unpacker, entry & 15); return entry >> 4; }
    uint32_t code = turnedAround(bits, QUICK_BITS);
    for (int length = QUICK_BITS + 1; length <= LONGEST_CODE; length++) {
        code = code << 1 | (bits >> (length - 1) & 1);
        uint32_t number = code - decoder->firstCodes[length];
        if (code >= decoder->firstCodes[length] && number < decoder->counts[length]) { dropBits(unpacker, length); return decoder->symbols[decoder->places[length] + number]; }
    }
    if (!unpacker->problem) unpacker->problem = ArchiveIsDamaged;
    return END_OF_BLOCK;
}

static void handOn(Unpacker *unpacker) {
    uint32_t count = unpacker->windowPlace - unpacker->handedOn;
    if (count && !unpacker->problem) unpacker->problem = unpacker->sink(unpacker->sinkContext, unpacker->window + unpacker->handedOn, count);
    unpacker->handedOn = unpacker->windowPlace;
    if (unpacker->windowPlace < sizeof unpacker->window) return;
    unpacker->windowPlace = unpacker->handedOn = 0;
    unpacker->isWindowFull = 1;
}
static void putByte(Unpacker *unpacker, uint8_t byte) {
    unpacker->window[unpacker->windowPlace++] = byte;
    if (unpacker->windowPlace == sizeof unpacker->window) handOn(unpacker);
}

static void copyBack(Unpacker *unpacker, uint32_t distance, uint32_t length) {
    if (distance > unpacker->windowPlace && !unpacker->isWindowFull) { unpacker->problem = ArchiveIsDamaged; return; }  // before the beginning
    uint32_t from = (unpacker->windowPlace - distance) & (sizeof unpacker->window - 1);
    if (from + length < sizeof unpacker->window && unpacker->windowPlace + length < sizeof unpacker->window) {
        uint8_t *to = unpacker->window + unpacker->windowPlace;
        const uint8_t *source = unpacker->window + from;
        unpacker->windowPlace += length;
        if (distance >= length) { memcpy(to, source, length); return; }
        while (length--) *to++ = *source++;     // it may copy what it has just written
        return;
    }
    while (length--) { putByte(unpacker, unpacker->window[from]); from = (from + 1) & (sizeof unpacker->window - 1); }
}

static void unpackPlainBlock(Unpacker *unpacker) {
    dropBits(unpacker, unpacker->bitCount & 7);
    uint32_t length = takeBits(unpacker, 16), check = takeBits(unpacker, 16);
    if (!unpacker->problem && (length ^ check) != 0xFFFF) unpacker->problem = ArchiveIsDamaged;
    while (length-- && !unpacker->problem) putByte(unpacker, (uint8_t)takeBits(unpacker, 8));
}

static int readDecoders(Unpacker *unpacker) {
    uint8_t lengths[LETTER_COUNT + DISTANCE_COUNT] = { 0 };
    int letterCount = (int)takeBits(unpacker, 5) + 257, distanceCount = (int)takeBits(unpacker, 5) + 1, listed = (int)takeBits(unpacker, 4) + 4;
    if (letterCount > USED_LETTERS || distanceCount > USED_DISTANCES) return 0;
    for (int index = 0; index < listed; index++) lengths[lengthOrder[index]] = (uint8_t)takeBits(unpacker, 3);
    if (!makeDecoder(&unpacker->distances, lengths, LENGTH_COUNT)) return 0;     // for a moment that of the lengths
    memset(lengths, 0, LENGTH_COUNT);
    for (int index = 0; index < letterCount + distanceCount && !unpacker->problem;) {
        int symbol = takeSymbol(unpacker, &unpacker->distances), times = 1;
        uint8_t length = (uint8_t)symbol;
        if (symbol == 16) { if (!index) return 0; length = lengths[index - 1]; times = 3 + (int)takeBits(unpacker, 2); }
        else if (symbol >= 17) { length = 0; times = symbol == 17 ? 3 + (int)takeBits(unpacker, 3) : 11 + (int)takeBits(unpacker, 7); }
        if (times > letterCount + distanceCount - index) return 0;
        while (times--) lengths[index++] = length;
    }
    return !unpacker->problem && lengths[END_OF_BLOCK] && makeDecoder(&unpacker->letters, lengths, letterCount) && makeDecoder(&unpacker->distances, lengths + letterCount, distanceCount);
}

static void unpackCodedBlock(Unpacker *unpacker) {
    while (!unpacker->problem) {
        int symbol = takeSymbol(unpacker, &unpacker->letters);
        if (symbol < END_OF_BLOCK) { putByte(unpacker, (uint8_t)symbol); continue; }
        if (symbol == END_OF_BLOCK) return;
        if (symbol >= USED_LETTERS) break;
        uint32_t length = copyBases[symbol - 257] + takeBits(unpacker, copyBits[symbol - 257]);
        int far = takeSymbol(unpacker, &unpacker->distances);
        if (far >= USED_DISTANCES) break;
        uint32_t distance = distanceBases[far] + takeBits(unpacker, distanceBits[far]);
        if (!unpacker->problem) copyBack(unpacker, distance, length);
    }
    if (!unpacker->problem) unpacker->problem = ArchiveIsDamaged;
}

static int inflate(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext, int isEarly) {
    Unpacker *unpacker = calloc(1, sizeof *unpacker);
    if (!unpacker) return ArchiveHasNoMemory;
    unpacker->source = source; unpacker->sourceContext = sourceContext;
    unpacker->sink = sink; unpacker->sinkContext = sinkContext;
    unpacker->isEarly = isEarly;
    for (int isLast = 0; !isLast && !unpacker->problem;) {
        isLast = (int)takeBits(unpacker, 1);
        uint32_t kind = takeBits(unpacker, 2);
        if (unpacker->problem) break;
        if (kind == 0) { unpackPlainBlock(unpacker); continue; }
        if (kind == 1) {
            uint8_t letters[LETTER_COUNT], distances[DISTANCE_COUNT];
            fillUsualLengths(letters, distances);
            makeDecoder(&unpacker->letters, letters, LETTER_COUNT);
            makeDecoder(&unpacker->distances, distances, DISTANCE_COUNT);
        } else if (kind == 3 || !readDecoders(unpacker)) { if (!unpacker->problem) unpacker->problem = ArchiveIsDamaged; break; }
        unpackCodedBlock(unpacker);
    }
    handOn(unpacker);
    int problem = unpacker->problem;
    free(unpacker);
    return problem;
}

int inflateBytes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext) { return inflate(source, sourceContext, sink, sinkContext, 0); }
int inflateAsItComes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext) { return inflate(source, sourceContext, sink, sinkContext, 1); }

// MARK: - Packing

#define BUFFER_BYTES (REACH * 8)
#define TOKEN_LIMIT 16384           // letters and copies of one block
#define PLAIN_LIMIT 65535           // bytes of a block that is not packed
#define HASH_BITS 15
#define NOWHERE 0xFFFFFFFFu
#define TOO_FAR_FOR_THREE 4096      // copying three bytes from further away costs more than the letters
#define OUTPUT_BYTES 16384

typedef struct { uint8_t lengths[LETTER_COUNT]; uint16_t codes[LETTER_COUNT]; } Coder;     // codes with their first bit lowest

typedef struct {
    ByteSource source;
    ByteSink sink;
    void *sourceContext, *sinkContext;
    int problem, hasEnded;
    int mostTries, goodLength, isLazy;          // what `effort` means
    uint8_t bytes[BUFFER_BYTES];
    uint32_t start, count;                      // of the buffer: which byte of all is its first, and how many are there
    uint32_t heads[1 << HASH_BITS], before[REACH];  // where the same three bytes, or some that look alike, were last, and before that
    uint16_t tokens[TOKEN_LIMIT], distances[TOKEN_LIMIT];   // a letter with distance 0, or a length
    int tokenCount;
    uint32_t blockStart;
    uint32_t letterUses[LETTER_COUNT], distanceUses[DISTANCE_COUNT];
    uint8_t copySymbols[LONGEST_COPY + 1];      // of lengths, less 257
    uint64_t bits;
    int bitCount;
    size_t outputCount;
    uint8_t output[OUTPUT_BYTES];
} Packer;

static void flushOutput(Packer *packer) {
    if (packer->outputCount && !packer->problem) packer->problem = packer->sink(packer->sinkContext, packer->output, packer->outputCount);
    packer->outputCount = 0;
}
static void putBits(Packer *packer, uint32_t value, int count) {
    packer->bits |= (uint64_t)value << packer->bitCount;
    packer->bitCount += count;
    while (packer->bitCount >= 8) {
        packer->output[packer->outputCount++] = (uint8_t)packer->bits;
        if (packer->outputCount == OUTPUT_BYTES) flushOutput(packer);
        packer->bits >>= 8;
        packer->bitCount -= 8;
    }
}

static int distanceSymbol(uint32_t distance) {
    if (distance <= 4) return (int)distance - 1;
    int top = 0;
    for (uint32_t rest = distance - 1; rest > 1; rest >>= 1) top++;     // two symbols for each power of two
    return top * 2 + (int)((distance - 1) >> (top - 1) & 1);
}

// Finds for each symbol how long its code should be so that all of it takes the fewest bits, with none longer than `longest`.
//
// Think of coins: for each symbol one of every value from a half to a half to the power `longest`, which costs as much as
// the symbol is used. Those that pay count - 1 for the least are wanted, and a symbol's code is as long as it has coins
// among them. From the smallest value on, the coins of one value and the pairs of the smaller ones are put in a row by
// what they cost. Of each row it is enough to know which places are pairs: the wanted ones are the first so many of the
// last row, and the pairs among those are the first of the row before.
static void chooseLengths(const uint32_t *uses, int count, int longest, uint8_t *lengths) {
    static const int rowCapacity = LETTER_COUNT * 2;
    uint16_t order[LETTER_COUNT];
    uint8_t isPair[LONGEST_CODE][LETTER_COUNT * 2];
    uint32_t costs[2][LETTER_COUNT * 2];
    int used = 0, rowCount = 0;
    memset(lengths, 0, (size_t)count);
    for (int symbol = 0; symbol < count; symbol++) {
        if (!uses[symbol]) continue;
        int place = used++;
        for (; place && uses[order[place - 1]] > uses[symbol]; place--) order[place] = order[place - 1];
        order[place] = (uint16_t)symbol;
    }
    if (used == 1) lengths[order[0]] = 1;
    if (used < 2) return;
    for (int row = 0; row < longest; row++) {
        const uint32_t *smaller = costs[row & 1];
        uint32_t *here = costs[~row & 1];
        int pairCount = rowCount / 2, coin = 0, pair = 0;
        for (rowCount = 0; (coin < used || pair < pairCount) && rowCount < rowCapacity; rowCount++) {
            uint32_t pairCost = pair < pairCount ? smaller[pair * 2] + smaller[pair * 2 + 1] : 0;
            int takesPair = coin == used || (pair < pairCount && pairCost < uses[order[coin]]);
            isPair[row][rowCount] = (uint8_t)takesPair;
            here[rowCount] = takesPair ? pairCost : uses[order[coin]];
            if (takesPair) pair++; else coin++;
        }
    }
    int wanted = used * 2 - 2;
    for (int row = longest - 1; row >= 0 && wanted; row--) {
        int pairs = 0;
        for (int place = 0; place < wanted; place++) pairs += isPair[row][place];
        for (int place = 0; place < wanted - pairs; place++) lengths[order[place]]++;
        wanted = pairs * 2;
    }
}

static void makeCoder(Coder *coder, int count) {
    uint32_t next[LONGEST_CODE + 2];
    findFirstCodes(coder->lengths, count, next);
    for (int symbol = 0; symbol < count; symbol++) if (coder->lengths[symbol]) coder->codes[symbol] = (uint16_t)turnedAround(next[coder->lengths[symbol]]++, coder->lengths[symbol]);
}

// The lengths of both codes in a row, with runs shortened, as they come before a block.
typedef struct {
    uint8_t symbols[USED_LETTERS + USED_DISTANCES], extras[USED_LETTERS + USED_DISTANCES];
    int count, letterCount, distanceCount, listed;
    Coder coder;
    uint32_t bitCount;
} Preface;

static int extraBitsOf(int symbol) { return symbol == 16 ? 2 : symbol == 17 ? 3 : symbol == 18 ? 7 : 0; }

static void addRun(Preface *preface, uint8_t length, int times) {
    int isFirst = length != 0;
    while (times) {
        int symbol = length, taken = 1, extra = 0;
        if (!length && times >= 3) { taken = times > 138 ? 138 : times; symbol = taken > 10 ? 18 : 17; extra = taken - (taken > 10 ? 11 : 3); }
        else if (!isFirst && times >= 3) { taken = times > 6 ? 6 : times; symbol = 16; extra = taken - 3; }
        preface->symbols[preface->count] = (uint8_t)symbol;
        preface->extras[preface->count++] = (uint8_t)extra;
        times -= taken;
        isFirst = 0;
    }
}

static void makePreface(Preface *preface, const Coder *letters, const Coder *distances) {
    uint8_t lengths[USED_LETTERS + USED_DISTANCES];
    uint32_t uses[LENGTH_COUNT] = { 0 };
    preface->count = 0;
    preface->letterCount = USED_LETTERS;
    preface->distanceCount = USED_DISTANCES;
    while (preface->letterCount > 257 && !letters->lengths[preface->letterCount - 1]) preface->letterCount--;
    while (preface->distanceCount > 1 && !distances->lengths[preface->distanceCount - 1]) preface->distanceCount--;
    int all = preface->letterCount + preface->distanceCount;
    memcpy(lengths, letters->lengths, (size_t)preface->letterCount);
    memcpy(lengths + preface->letterCount, distances->lengths, (size_t)preface->distanceCount);
    for (int start = 0, end; start < all; start = end) {
        for (end = start + 1; end < all && lengths[end] == lengths[start]; end++) {}
        addRun(preface, lengths[start], end - start);
    }
    for (int index = 0; index < preface->count; index++) uses[preface->symbols[index]]++;
    chooseLengths(uses, LENGTH_COUNT, 7, preface->coder.lengths);
    makeCoder(&preface->coder, LENGTH_COUNT);
    preface->listed = LENGTH_COUNT;
    while (preface->listed > 4 && !preface->coder.lengths[lengthOrder[preface->listed - 1]]) preface->listed--;
    preface->bitCount = 14 + 3 * (uint32_t)preface->listed;
    for (int index = 0; index < preface->count; index++) preface->bitCount += (uint32_t)(preface->coder.lengths[preface->symbols[index]] + extraBitsOf(preface->symbols[index]));
}

static void writePreface(Packer *packer, const Preface *preface) {
    putBits(packer, (uint32_t)preface->letterCount - 257, 5);
    putBits(packer, (uint32_t)preface->distanceCount - 1, 5);
    putBits(packer, (uint32_t)preface->listed - 4, 4);
    for (int index = 0; index < preface->listed; index++) putBits(packer, preface->coder.lengths[lengthOrder[index]], 3);
    for (int index = 0; index < preface->count; index++) {
        int symbol = preface->symbols[index];
        putBits(packer, preface->coder.codes[symbol], preface->coder.lengths[symbol]);
        putBits(packer, preface->extras[index], extraBitsOf(symbol));
    }
}

// How many bits the block's letters and copies take, but for what follows the symbols: that is the same in every code.
static uint32_t bitsWith(const Packer *packer, const Coder *letters, const Coder *distances) {
    uint32_t bits = 0;
    for (int symbol = 0; symbol < USED_LETTERS; symbol++) bits += packer->letterUses[symbol] * letters->lengths[symbol];
    for (int symbol = 0; symbol < USED_DISTANCES; symbol++) bits += packer->distanceUses[symbol] * distances->lengths[symbol];
    return bits;
}

static void writeTokens(Packer *packer, const Coder *letters, const Coder *distances) {
    for (int index = 0; index < packer->tokenCount; index++) {
        uint32_t token = packer->tokens[index], distance = packer->distances[index];
        if (!distance) { putBits(packer, letters->codes[token], letters->lengths[token]); continue; }
        int copy = packer->copySymbols[token], far = distanceSymbol(distance);
        putBits(packer, letters->codes[copy + 257], letters->lengths[copy + 257]);
        putBits(packer, token - copyBases[copy], copyBits[copy]);
        putBits(packer, distances->codes[far], distances->lengths[far]);
        putBits(packer, distance - distanceBases[far], distanceBits[far]);
    }
    putBits(packer, letters->codes[END_OF_BLOCK], letters->lengths[END_OF_BLOCK]);
}

static void writePlain(Packer *packer, uint32_t from, uint32_t byteCount, int isLast) {
    putBits(packer, (uint32_t)isLast, 1);
    putBits(packer, 0, 2);
    putBits(packer, 0, -packer->bitCount & 7);
    putBits(packer, byteCount, 16);
    putBits(packer, byteCount ^ 0xFFFF, 16);
    for (uint32_t index = 0; index < byteCount; index++) putBits(packer, packer->bytes[from - packer->start + index], 8);
}

// Writes what has gathered in whichever of the three ways takes the fewest bits.
static void endBlock(Packer *packer, uint32_t end, int isLast) {
    Coder own[2] = { { { 0 }, { 0 } }, { { 0 }, { 0 } } }, usual[2];
    Preface preface;
    memset(&preface, 0, sizeof preface);
    memset(usual, 0, sizeof usual);
    uint32_t following = 0, byteCount = end - packer->blockStart;
    packer->letterUses[END_OF_BLOCK] = 1;
    for (int copy = 0; copy < 29; copy++) following += packer->letterUses[257 + copy] * copyBits[copy];
    for (int far = 0; far < USED_DISTANCES; far++) following += packer->distanceUses[far] * distanceBits[far];
    chooseLengths(packer->letterUses, USED_LETTERS, LONGEST_CODE, own[0].lengths);
    chooseLengths(packer->distanceUses, USED_DISTANCES, LONGEST_CODE, own[1].lengths);
    makePreface(&preface, &own[0], &own[1]);
    fillUsualLengths(usual[0].lengths, usual[1].lengths);
    uint32_t ownBits = preface.bitCount + bitsWith(packer, &own[0], &own[1]), usualBits = bitsWith(packer, &usual[0], &usual[1]);
    uint32_t fewest = (ownBits < usualBits ? ownBits : usualBits) + following;
    if (byteCount <= PLAIN_LIMIT && packer->blockStart >= packer->start && byteCount * 8 + 32 + 7 < fewest) writePlain(packer, packer->blockStart, byteCount, isLast);
    else {
        int isOwn = ownBits < usualBits;
        Coder *coders = isOwn ? own : usual;
        putBits(packer, (uint32_t)isLast, 1);
        putBits(packer, isOwn ? 2 : 1, 2);
        if (isOwn) writePreface(packer, &preface);
        makeCoder(&coders[0], isOwn ? USED_LETTERS : LETTER_COUNT);
        makeCoder(&coders[1], isOwn ? USED_DISTANCES : DISTANCE_COUNT);
        writeTokens(packer, &coders[0], &coders[1]);
    }
    packer->tokenCount = 0;
    packer->blockStart = end;
    memset(packer->letterUses, 0, sizeof packer->letterUses);
    memset(packer->distanceUses, 0, sizeof packer->distanceUses);
}

static void addToken(Packer *packer, uint32_t token, uint32_t distance) {
    packer->tokens[packer->tokenCount] = (uint16_t)token;
    packer->distances[packer->tokenCount++] = (uint16_t)distance;       // REACH itself still has room there
    if (!distance) { packer->letterUses[token]++; return; }
    packer->letterUses[257 + packer->copySymbols[token]]++;
    packer->distanceUses[distanceSymbol(distance)]++;
}

// Has as much in the buffer as there is, and in front of `place` all that a copy can reach.
static void fillBuffer(Packer *packer, uint32_t place) {
    uint32_t kept = place > REACH ? place - REACH : 0;
    if (place - packer->blockStart <= PLAIN_LIMIT && packer->blockStart < kept) kept = packer->blockStart;
    if (kept > packer->start) {
        memmove(packer->bytes, packer->bytes + (kept - packer->start), packer->count - (kept - packer->start));
        packer->count -= kept - packer->start;
        packer->start = kept;
    }
    while (!packer->hasEnded && packer->count < BUFFER_BYTES) {
        long got = packer->source(packer->sourceContext, packer->bytes + packer->count, BUFFER_BYTES - packer->count);
        if (got < 0) packer->problem = ArchiveFailedToRead;
        if (got <= 0) packer->hasEnded = 1; else packer->count += (uint32_t)got;
    }
}

static uint32_t noteThree(Packer *packer, uint32_t place) {
    const uint8_t *bytes = packer->bytes + (place - packer->start);
    uint32_t hash = ((uint32_t)bytes[0] | (uint32_t)bytes[1] << 8 | (uint32_t)bytes[2] << 16) * 0x9E3779B1u >> (32 - HASH_BITS), last = packer->heads[hash];
    packer->before[place & (REACH - 1)] = last;
    packer->heads[hash] = place;
    return last;
}

// The longest copy for what is at `place`, longer than `known`, and how far back it is; `candidate` is where to begin looking.
static uint32_t findCopy(const Packer *packer, uint32_t place, uint32_t candidate, uint32_t known, uint32_t *distance) {
    const uint8_t *here = packer->bytes + (place - packer->start);
    uint32_t left = packer->start + packer->count - place, most = left < LONGEST_COPY ? left : LONGEST_COPY, best = known;
    if (best >= most) return known;
    for (int tries = packer->mostTries; tries && candidate != NOWHERE && candidate < place && place - candidate <= REACH && candidate >= packer->start; tries--) {
        const uint8_t *there = packer->bytes + (candidate - packer->start);
        if (there[best] == here[best] && there[0] == here[0] && there[1] == here[1]) {
            uint32_t length = 2;
            while (length < most && there[length] == here[length]) length++;
            if (length > best && (length > SHORTEST_COPY || (length == SHORTEST_COPY && place - candidate <= TOO_FAR_FOR_THREE))) {
                best = length;
                *distance = place - candidate;
                if (best == most) break;
            }
        }
        uint32_t next = packer->before[candidate & (REACH - 1)];
        if (next != NOWHERE && next >= candidate) break;    // that place is another's by now
        candidate = next;
    }
    return best;
}

static void packAll(Packer *packer) {
    uint32_t place = 0, heldLength = 0, heldDistance = 0;
    int holdsLetter = 0;            // the byte before `place`, for which a copy was found, or none, is not written yet
    fillBuffer(packer, 0);
    while (!packer->problem) {
        uint32_t end = packer->start + packer->count;
        if (end - place <= LONGEST_COPY + SHORTEST_COPY && !packer->hasEnded) { fillBuffer(packer, place); continue; }
        if (packer->tokenCount >= TOKEN_LIMIT - 2) endBlock(packer, place - (uint32_t)holdsLetter, 0);
        if (place == end) break;
        uint32_t length = SHORTEST_COPY - 1, distance = 0;
        if (end - place >= SHORTEST_COPY) {
            uint32_t candidate = noteThree(packer, place);
            // A copy that begins one byte later is only worth it if it is longer.
            if (heldLength < (uint32_t)packer->goodLength) length = findCopy(packer, place, candidate, heldLength > length ? heldLength : length, &distance);
        }
        if (holdsLetter && heldLength >= SHORTEST_COPY && !distance) {
            addToken(packer, heldLength, heldDistance);
            uint32_t next = place - 1 + heldLength;
            while (++place < next) if (end - place >= SHORTEST_COPY) noteThree(packer, place);
            holdsLetter = 0;
            heldLength = 0;
            continue;
        }
        if (holdsLetter) addToken(packer, packer->bytes[place - 1 - packer->start], 0);
        holdsLetter = 0;
        heldLength = 0;
        if (distance && !packer->isLazy) {
            addToken(packer, length, distance);
            uint32_t next = place + length;
            while (++place < next) if (end - place >= SHORTEST_COPY) noteThree(packer, place);
            continue;
        }
        holdsLetter = 1;
        if (distance) { heldLength = length; heldDistance = distance; }
        place++;
    }
    if (packer->problem) return;
    if (holdsLetter) addToken(packer, packer->bytes[place - 1 - packer->start], 0);     // no copy is held here: one of three bytes would reach beyond the end
    endBlock(packer, place, 1);
}

static void wrapAll(Packer *packer) {
    for (int isLast = 0; !isLast && !packer->problem;) {
        uint32_t end = packer->start + packer->count;
        packer->start = end;
        packer->count = 0;
        while (!packer->hasEnded && packer->count < PLAIN_LIMIT) {
            long got = packer->source(packer->sourceContext, packer->bytes + packer->count, PLAIN_LIMIT - packer->count);
            if (got < 0) packer->problem = ArchiveFailedToRead;
            if (got <= 0) packer->hasEnded = 1; else packer->count += (uint32_t)got;
        }
        isLast = packer->hasEnded;
        writePlain(packer, packer->start, packer->count, isLast);
    }
}

int deflateBytes(ByteSource source, void *sourceContext, ByteSink sink, void *sinkContext, int effort) {
    static const uint16_t tries[10] = { 0, 4, 8, 16, 24, 48, 96, 192, 512, 4096 }, goodLengths[10] = { 0, 16, 16, 32, 32, 64, 128, 258, 258, 258 };
    Packer *packer = calloc(1, sizeof *packer);
    if (!packer) return ArchiveHasNoMemory;
    effort = effort < 0 ? 0 : effort > 9 ? 9 : effort;
    packer->source = source; packer->sourceContext = sourceContext;
    packer->sink = sink; packer->sinkContext = sinkContext;
    packer->mostTries = tries[effort];
    packer->goodLength = goodLengths[effort];
    packer->isLazy = effort > 2;
    memset(packer->heads, 0xFF, sizeof packer->heads);
    memset(packer->before, 0xFF, sizeof packer->before);
    for (int copy = 0; copy < 29; copy++) for (int length = copyBases[copy]; length <= (copy < 28 ? copyBases[copy + 1] - 1 : LONGEST_COPY); length++) packer->copySymbols[length] = (uint8_t)copy;
    if (effort) packAll(packer); else wrapAll(packer);
    putBits(packer, 0, -packer->bitCount & 7);
    flushOutput(packer);
    int problem = packer->problem;
    free(packer);
    return problem;
}
