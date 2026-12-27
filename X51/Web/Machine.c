// What scripts need from the computer they run on: memory, its clocks and random numbers.
#include <stdlib.h>
#include <string.h>
#include "X51.h"
#include "Machine.h"

// MARK: - Memory. Scripts take and give back a great many pieces, for which malloc's one list is
// too slow: here there is a list for every size, of which there are four between two powers of two.

typedef struct Piece { _Alignas(8) struct Piece *next; uint32_t size, list; } Piece;    // in front of each; list LARGE: it is malloc's
_Static_assert(sizeof(Piece) % 8 == 0, "what comes after it begins at a multiple of 8");
#define LISTS 60                    // the last ones are for up to 1 MB
#define PIECE_MOST (1u << 20)
#define LARGE LISTS
#define SHARED (LISTS + 1)          // it is a share of its own
#define GROWING (LISTS + 2)         // it has addresses behind it, too, which are no memory until something is written there: `next` says how many bytes in all
#define GROWS_TO 16                 // times what it is
#define MOST_GROWING (64u << 20)    // bytes of addresses for one,
#define ALL_GROWING (256u << 20)    // and for all: others need addresses, too
#define SHEET_BYTES (256u << 10)    // that they are cut from

static Piece *pieces[LISTS];
static char *sheet;
static size_t sheetLeft, sheetTotal, growingTotal;
// A program has half a gigabyte of addresses for its heap, whatever there is of memory, and what is not a script's needs some of
// that too. So a page that wants much gets it as shares, of which there may be more, but only so many.
#define SHARES_FROM (32u << 20)     // when so much has come from the heap
#define SHARE_SHEET (8u << 20)

static void *shared(size_t size) { uint32_t share; return x51CreateShare((uint32_t)size, X51ShareMain, &share); }

static uint32_t listFor(size_t size, uint32_t *rounded) {
    if (size <= 64) { uint32_t list = size ? (uint32_t)(size - 1) / 16 : 0; *rounded = (list + 1) * 16; return list; }
    uint32_t power = 6;
    while ((size - 1) >> (power + 1)) power++;
    uint32_t quarter = 1u << (power - 2), part = ((uint32_t)size - 1 - (1u << power)) / quarter;
    *rounded = (1u << power) + (part + 1) * quarter;
    return 4 + (power - 6) * 4 + part;
}

static void *takeMemory(void *context, size_t size) {
    uint32_t rounded, list = LARGE;
    if (size > 0x40000000) return NULL;
    if (size <= PIECE_MOST) list = listFor(size, &rounded);
    if (list >= LISTS) {
        Piece *piece = shared(sizeof *piece + size);        // which is given back at once
        if (piece) { *piece = (Piece){ NULL, (uint32_t)size, SHARED }; return piece + 1; }
        piece = malloc(sizeof *piece + size);
        if (!piece) return NULL;
        *piece = (Piece){ NULL, (uint32_t)size, LARGE };
        return piece + 1;
    }
    Piece *piece = pieces[list];
    if (piece) { pieces[list] = piece->next; return piece + 1; }
    size_t needed = sizeof *piece + rounded;
    if (sheetLeft < needed) { // what is left of the old one is lost, which is less than a piece
        size_t bytes = SHARE_SHEET;
        char *taken = sheetTotal >= SHARES_FROM ? shared(bytes) : NULL;
        if (!taken) {
            bytes = needed > SHEET_BYTES / 8 ? needed : SHEET_BYTES;
            taken = malloc(bytes);
            if (!taken) return NULL;
            sheetTotal += bytes;
            if (bytes == needed) { piece = (Piece *)(void *)taken; *piece = (Piece){ NULL, rounded, list }; return piece + 1; }
        }
        sheet = taken;
        sheetLeft = bytes;
    }
    piece = (Piece *)(void *)sheet;
    sheet += needed;
    sheetLeft -= needed;
    *piece = (Piece){ NULL, rounded, list };
    return piece + 1;
}

static void giveMemory(void *context, void *memory) {
    Piece *piece = (Piece *)memory - 1;
    if (!memory) return;
    if (piece->list == LARGE) { free(piece); return; }
    if (piece->list == SHARED) { x51UnmapShare(piece); return; }
    if (piece->list == GROWING) { growingTotal -= (uintptr_t)piece->next; x51UnmapMemory(piece); return; }
    piece->next = pieces[piece->list];
    pieces[piece->list] = piece;
}

static size_t sizeOfMemory(const void *memory) { return memory ? ((const Piece *)memory - 1)->size : 0; }

static void *clearedMemory(void *context, size_t count, size_t size) {
    void *memory = size && count > 0x40000000 / size ? NULL : takeMemory(NULL, count * size);
    return memory ? memset(memory, 0, count * size) : NULL;
}

static void *resizeMemory(void *context, void *memory, size_t size) {
    if (!memory) return takeMemory(NULL, size);
    if (!size) { giveMemory(NULL, memory); return NULL; }
    size_t old = sizeOfMemory(memory);
    if (size <= old && size >= old / 2) return memory;
    Piece *piece = (Piece *)memory - 1;
    if (size > old && size <= 0x40000000) {
        if (piece->list == GROWING && size <= (uintptr_t)piece->next - sizeof *piece) { piece->size = (uint32_t)size; return memory; }
        size_t bytes = size < MOST_GROWING / GROWS_TO ? size * GROWS_TO : MOST_GROWING;
        if (size > PIECE_MOST && size <= MOST_GROWING / 2 && growingTotal + bytes <= ALL_GROWING) { // so the next times nothing has to be moved
            Piece *grown = x51MapMemory(bytes);
            if (grown) {
                growingTotal += bytes;
                *grown = (Piece){ (Piece *)(uintptr_t)bytes, (uint32_t)size, GROWING };
                memcpy(grown + 1, memory, old);
                giveMemory(NULL, memory);
                return grown + 1;
            }
        }
    }
    // Large things that grow will go on growing.
    void *moved = takeMemory(NULL, size > old && size > 4096 ? size + size / 2 : size);
    if (!moved && size > old) moved = takeMemory(NULL, size);
    if (!moved) return size <= old ? memory : NULL;
    memcpy(moved, memory, old < size ? old : size);
    giveMemory(NULL, memory);
    return moved;
}

// MARK: - Clocks and random numbers

static int64_t offset;      // seconds the clock its owner sets is ahead of universal time

static int64_t uptime(void *context) {
    struct X51Clock clock;
    x51ReadUptime(&clock);
    return (int64_t)clock.uptimeSeconds * 1000000000 + (int64_t)clock.uptimeMicroseconds * 1000;
}

// Whole seconds are read from the clock once; from there on it is counted as finely as the uptime.
static int64_t universalTime(void *context) {
    static int64_t start;
    if (!start) {
        struct X51Clock clock;
        x51ReadClock(&clock);
        start = ((int64_t)clock.wallSeconds - offset) * 1000000000 - ((int64_t)clock.uptimeSeconds * 1000000000 + (int64_t)clock.uptimeMicroseconds * 1000);
    }
    return start + uptime(NULL);
}

static int minutesToUniversal(void *context, int64_t moment) { return (int)(-offset / 60); }
static int randomBytes(void *context, uint8_t *bytes, size_t count) {
    if (x51Random(bytes, count) >= 0) return 0;
    uint32_t number = x51Milliseconds();        // a computer without them: only Math.random() and hash tables use these
    for (size_t index = 0; index < count; index++) { number = number * 69069 + 1; bytes[index] = (uint8_t)(number >> 24); }
    return 0;
}

const JSRuntimeOptions *machineForScripts(void) {
    static const JSMallocFunctions memory = { clearedMemory, takeMemory, giveMemory, resizeMemory, sizeOfMemory };
    static const JSRuntimeOptions options = {
        .version = JS_RUNTIME_OPTIONS_VERSION, .malloc_functions = &memory, .random_bytes = randomBytes, .realtime_clock = universalTime, .monotonic_clock = uptime, .timezone_offset = minutesToUniversal
    };
    struct X51NetworkInformation network;
    if (x51ControlNetwork(X51NetworkGetInformation, (uintptr_t)&network) >= 0) offset = network.clockOffset;
    return &options;
}
