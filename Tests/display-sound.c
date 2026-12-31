// What DisplaySound.h makes of the list a display's firmware has of the sound a screen takes, and what it asks when one comes, plays
// and goes, on the Mac with a made-up firmware:
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi -IX51/Kernel/AppleSilicon Tests/display-sound.c -o /tmp/display-sound && /tmp/display-sound
#include <assert.h>
#include <sanitizer/asan_interface.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_DISPLAY_FIRMWARE_H  // the firmware itself stays out
#define DISPLAY_NAME "Screen"
#define OWN_SOUND screenSound
#define SOUND_RATE 44100u
#define PATIENCE_MILLISECONDS 1000u
#define TALK_BYTES 0x8000u
#define kernelPrint printf
enum { PostSound = 0x29 };
typedef struct { uint32_t words[16]; } CallHead;
typedef struct { uint32_t post; const char *service; uint8_t *answer; uint32_t status; int isFound, comesLater; } Talk;
typedef struct { volatile int isThere; volatile uint32_t bits; volatile int runs, isWanted; } MonitorSound;
static MonitorSound screenSound;
static uint32_t wakes;
static void wakeSound(void) { wakes++; }
static int call(Talk *talk, uint32_t group, uint32_t what, const void *values, uint32_t given, uint32_t byteCount, uint32_t milliseconds);
#include "DisplaySound.h"

static uint8_t list[4096], answer[TALK_BYTES];
static uint32_t length;
static void put(const void *bytes, uint32_t count) { memcpy(list + length, bytes, count); length += count; }
static void word(uint32_t kind, uint32_t size) { length = (length + 3) & ~3u; uint32_t value = 1u << 31 | kind << 24 | size; put(&value, 4); }
static void text(const char *name) { word(ToldText, (uint32_t)strlen(name)); put(name, (uint32_t)strlen(name)); }
static void number(int64_t value) { word(ToldNumber, 64); put(&value, 8); }
static void sort(uint32_t rate, uint32_t bits, uint32_t channels, uint8_t mark) {
    uint8_t format[FORMAT_BYTES];
    memset(format, mark, sizeof format);
    word(ToldNames, 5);
    text("AudioChannelLayoutElements"); word(ToldList, 2);
    for (uint32_t index = 0; index < 2; index++) {
        word(ToldNames, 2);
        text("ChannelLayout"); word(ToldList, 2); text("Front Left"); text("Front Right");
        text("ActiveChannelCount"); number(index ? channels : 6);
    }
    text("IsVirtual"); word(ToldTruth, 0);
    text("SampleSize"); number(bits);
    text("ElementData"); word(ToldBytes, FORMAT_BYTES); put(format, FORMAT_BYTES);
    text("StreamSampleRate"); number(rate);
}
static void allSorts(void) { length = 0; word(ToldList, 5); sort(48000, 24, 2, 1); sort(44100, 16, 2, 2); sort(44100, 24, 8, 3); sort(44100, 24, 2, 4); sort(44100, 20, 2, 5); }

static uint32_t asked[16], askedCount, refused;
static int call(Talk *talk, uint32_t group, uint32_t what, const void *values, uint32_t given, uint32_t byteCount, uint32_t milliseconds) {
    (void)milliseconds;
    assert(askedCount < 16 && given <= byteCount);
    asked[askedCount++] = what;
    talk->status = what == refused ? 5 : 0;
    if (what == refused) return 0;
    if (what == SoundWhatScreenTakes) {
        ListHead head;
        memcpy(&head, values, sizeof head);
        assert(group == 1 && head.capacity == LIST_BYTES && byteCount == sizeof head + LIST_BYTES);
        head.byteCount = length + 4;
        memcpy(talk->answer + sizeof(CallHead), &head, sizeof head);
        memcpy(talk->answer + sizeof(CallHead) + sizeof head + 4, list, length);
    } else assert(group == 0);
    if (what == SoundPrepares || what == SoundStarts) assert(given == FORMAT_BYTES && byteCount == 64 && ((const uint8_t *)values)[0] == 4);
    return 1;
}
static void wasAsked(uint32_t first, uint32_t second) { assert(askedCount == 2 && asked[0] == first && asked[1] == second); askedCount = 0; }

int main(void) {
    allSorts();
    SoundKind kind = chooseSound(list, length);
    assert(kind.rate == 44100 && kind.bits == 24 && kind.format[0] == 4 && kind.format[FORMAT_BYTES - 1] == 4);
    for (uint32_t part = 0; part < length; part++) {        // cut off anywhere it is not read beyond its end
        uint8_t cut[4096];
        memcpy(cut, list, part);
        __asan_poison_memory_region(cut + part, sizeof cut - part);
        chooseSound(cut, part);
        __asan_unpoison_memory_region(cut, sizeof cut);
    }
    uint32_t seed = 1;
    for (int turn = 0; turn < 200000; turn++) {             // nor when it is broken
        uint8_t broken[4096];
        memcpy(broken, list, length);
        for (int change = 0; change < 3; change++) { seed = seed * 1664525 + 1013904223; broken[(seed >> 8) % length] = (uint8_t)(seed >> 24); }
        chooseSound(broken, length);
    }

    sound.answer = answer;
    tendSound(); assert(!askedCount && !screenSound.isThere);                                    // a screen without sound
    sound.isFound = 1; tendSound(); wasAsked(SoundOpens, SoundWhatScreenTakes); assert(screenSound.isThere && screenSound.bits == 24 && wakes == 1);
    tendSound(); assert(!askedCount);
    screenSound.isWanted = 1; tendSound(); wasAsked(SoundPrepares, SoundStarts); assert(screenSound.runs);
    screenSound.isWanted = 0; tendSound(); wasAsked(SoundStops, SoundForgets); assert(!screenSound.runs && screenSound.isThere);
    screenSound.isWanted = 1; tendSound(); askedCount = 0; sound.isFound = 0; tendSound(); assert(!askedCount && !screenSound.isThere && !screenSound.runs);    // unplugged
    screenSound.isWanted = 0; sound.isFound = 1; tendSound(); askedCount = 0; assert(screenSound.isThere);
    refused = SoundStarts; screenSound.isWanted = 1; tendSound(); assert(!screenSound.isThere && !screenSound.runs);
    sound.isFound = 0; tendSound(); refused = 0; askedCount = 0; screenSound.isWanted = 0;
    length = 0; word(ToldList, 1); sort(48000, 24, 2, 1); sound.isFound = 1; tendSound(); assert(!screenSound.isThere);     // none X51 can make
    puts("right");
}
