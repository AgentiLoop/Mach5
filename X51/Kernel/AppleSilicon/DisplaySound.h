// The sound of a screen, as the display processor's firmware has it: a service that is only there while the screen can play
// something. It says what the screen takes, prepares the link for one of those, and starts it. The samples come another way
// (SoundHelper.c). For who includes this as for DisplayFirmware.h, with DISPLAY_NAME for what is printed.
#include "DisplayFirmware.h"

static Talk sound = { .post = PostSound, .service = "dcpav-audio-interface-epic", .comesLater = 1 };
enum { SoundOpens = 4, SoundPrepares = 6, SoundStarts = 7, SoundStops = 10, SoundForgets = 11, SoundWhatScreenTakes = 16 };     // of the firmware 13.5
#define SOUND_CALL_BYTES        64u
#define FORMAT_BYTES            24u             // what the firmware knows a kind of sound by
#define LIST_BYTES              0x4000u
typedef struct { uint64_t capacity, unused[3], byteCount, unused2; } ListHead;
_Static_assert(sizeof(ListHead) == 48 && sizeof(CallHead) + sizeof(ListHead) + LIST_BYTES <= TALK_BYTES, "room for it");

// MARK: - Its list of what the screen takes: values with a word before each, which has the kind and how many or how long

typedef struct { const uint8_t *bytes; uint32_t length, place; int isBroken; } Told;
enum { ToldNames = 1, ToldList = 2, ToldNumber = 4, ToldText = 9, ToldBytes = 10, ToldTruth = 11 };
#define DEEPEST                 8u

static uint32_t tellKind(Told *told, uint32_t *size) {
    uint32_t word = 0;
    told->place = (told->place + 3) & ~3u;
    if (told->place > told->length || told->length - told->place < 4) { told->isBroken = 1; return 0; }
    memcpy(&word, told->bytes + told->place, 4);
    told->place += 4;
    *size = word & 0xFFFFFF;
    return word >> 24 & 31;
}
static const uint8_t *tellBytes(Told *told, uint32_t count) {
    const uint8_t *bytes = told->bytes + told->place;
    if (told->isBroken || told->place > told->length || count > told->length - told->place) { told->isBroken = 1; return NULL; }
    told->place += count;
    return bytes;
}
static void passValue(Told *told, uint32_t depth) {
    uint32_t size = 0, kind = tellKind(told, &size);
    if (told->isBroken) return;
    if (kind == ToldNumber) { tellBytes(told, 8); return; }
    if (kind == ToldText || kind == ToldBytes) { tellBytes(told, size); return; }
    if (kind == ToldTruth) return;
    if ((kind != ToldNames && kind != ToldList) || depth == DEEPEST) { told->isBroken = 1; return; }
    for (uint32_t index = 0; index < size && !told->isBroken; index++) { if (kind == ToldNames) passValue(told, depth + 1); passValue(told, depth + 1); }
}
static uint32_t enter(Told *told, uint32_t wanted) {       // how many are in it
    uint32_t size = 0;
    if (tellKind(told, &size) != wanted) told->isBroken = 1;
    return told->isBroken ? 0 : size;
}
static int isNext(Told *told, const char *name) {       // the text there; it is passed if it is this one
    Told after = *told;
    uint32_t size = 0, length = 0;
    while (name[length]) length++;
    if (tellKind(&after, &size) != ToldText || size != length) return 0;
    const uint8_t *bytes = tellBytes(&after, size);
    if (!bytes || memcmp(bytes, name, length)) return 0;
    *told = after;
    return 1;
}
static uint32_t tellNumber(Told *told) {
    uint32_t size = 0, low = 0;
    const uint8_t *bytes = tellKind(told, &size) == ToldNumber ? tellBytes(told, 8) : NULL;
    if (bytes) memcpy(&low, bytes, 4); else told->isBroken = 1;
    return low;
}

typedef struct { uint32_t rate, bits; uint8_t format[FORMAT_BYTES]; } SoundKind;
// The best of the kinds with two channels: SOUND_RATE a second, and 24 bits before 16. A rate of 0: there is none.
static SoundKind chooseSound(const uint8_t *bytes, uint32_t length) {
    SoundKind best = { .rate = 0 };
    Told told = { .bytes = bytes, .length = length };
    for (uint32_t count = enter(&told, ToldList); count && !told.isBroken; count--) {
        SoundKind kind = { .rate = 0 };
        int isStereo = 0, hasFormat = 0;
        for (uint32_t names = enter(&told, ToldNames); names && !told.isBroken; names--) {
            if (isNext(&told, "StreamSampleRate")) kind.rate = tellNumber(&told);
            else if (isNext(&told, "SampleSize")) kind.bits = tellNumber(&told);
            else if (isNext(&told, "ElementData")) {
                uint32_t size = 0;
                const uint8_t *format = tellKind(&told, &size) == ToldBytes ? tellBytes(&told, size) : NULL;
                hasFormat = format && size >= FORMAT_BYTES;
                if (hasFormat) memcpy(kind.format, format, FORMAT_BYTES);
            }
            else if (isNext(&told, "AudioChannelLayoutElements")) {
                for (uint32_t layouts = enter(&told, ToldList); layouts && !told.isBroken; layouts--) for (uint32_t pairs = enter(&told, ToldNames); pairs && !told.isBroken; pairs--) {
                    if (isNext(&told, "ActiveChannelCount")) isStereo |= tellNumber(&told) == 2; else { passValue(&told, 0); passValue(&told, 0); }
                }
            }
            else { passValue(&told, 0); passValue(&told, 0); }
        }
        if (told.isBroken || !isStereo || !hasFormat || kind.rate != SOUND_RATE || (kind.bits != 16 && kind.bits != 24)) continue;
        if (!best.rate || kind.bits > best.bits) best = kind;
    }
    return best;
}

// MARK: - Playing

static SoundKind soundKind;
static int isSoundOpen;

static int callSound(uint32_t what, const void *values, uint32_t given) { return call(&sound, 0, what, values, given, SOUND_CALL_BYTES, PATIENCE_MILLISECONDS); }

static int learnSound(void) {
    const ListHead head = { .capacity = LIST_BYTES };
    ListHead told;
    if (!call(&sound, 0, SoundOpens, NULL, 0, 32, PATIENCE_MILLISECONDS)) return 0;
    if (!call(&sound, 1, SoundWhatScreenTakes, &head, sizeof head, (uint32_t)sizeof head + LIST_BYTES, PATIENCE_MILLISECONDS)) return 0;
    memcpy(&told, sound.answer + sizeof(CallHead), sizeof told);
    uint32_t length = told.byteCount < LIST_BYTES ? (uint32_t)told.byteCount : LIST_BYTES;
    soundKind = length > 4 ? chooseSound(sound.answer + sizeof(CallHead) + sizeof told + 4, length - 4) : (SoundKind){ .rate = 0 };     // it begins with a word that says what it is
    return 1;
}
static void loseSound(void) {
    MonitorSound *mine = &OWN_SOUND;
    if (!isSoundOpen) return;
    isSoundOpen = mine->isThere = mine->runs = 0;
    kernelPrint(DISPLAY_NAME ": its sound is gone\n");
    wakeSound();
}
// Now and then: what is there is told to Sound.c, and what that wants is done.
static void tendSound(void) {
    MonitorSound *mine = &OWN_SOUND;
    if (!sound.isFound) { loseSound(); return; }
    if (!isSoundOpen) {
        isSoundOpen = 1;
        int isRight = learnSound();
        mine->bits = soundKind.bits;
        mine->isThere = isRight && soundKind.rate;
        if (mine->isThere) kernelPrint(DISPLAY_NAME ": it plays sound, %u a second of %u bits\n", (unsigned)soundKind.rate, (unsigned)soundKind.bits);
        else kernelPrint(DISPLAY_NAME ": it has sound, but %s\n", isRight ? "none X51 can make" : "does not say which");
        wakeSound();
    }
    if (!mine->isThere || mine->runs == mine->isWanted) return;
    int isRight;
    if (mine->isWanted) isRight = callSound(SoundPrepares, soundKind.format, FORMAT_BYTES) && callSound(SoundStarts, soundKind.format, FORMAT_BYTES);
    else isRight = callSound(SoundStops, NULL, 0) && callSound(SoundForgets, NULL, 0);
    mine->runs = mine->isWanted && isRight;
    if (!isRight) { mine->isThere = 0; kernelPrint(DISPLAY_NAME ": its sound does not %s: %x\n", mine->isWanted ? "start" : "stop", (unsigned)sound.status); }
    wakeSound();
}
