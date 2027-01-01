// Sound.c with a made-up M1 around it, on the Mac: what the loudspeaker and a monitor get, which of them, and in which order
// all of it is switched on and off.
// clang -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -IX51/Kernel/RaspberryPi -IX51/Shared Tests/loudspeaker.c -o /tmp/loudspeaker && /tmp/loudspeaker
#include <assert.h>
#include <math.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define X51_PERIPHERALS_H       // the kernel's own headers stay out
typedef uint64_t PhysicalAddress;
typedef uintptr_t UserAddress;
#include "DriverKernel.h"
#define X51_LONGEST_SOUND 65536
enum { X51ErrorDevice = 1, X51ErrorInvalid = 2 };
#define kernelPrint printf
#define formatText snprintf
#define SOUND_RATE 44100u
#define HELPER_PIECES 8u
#define HELPER_PIECE_BYTES 4096u
typedef struct { volatile int isThere; volatile uint32_t bits; volatile int runs, isWanted; } MonitorSound;
static int volumeIsMounted(void) { return 1; }
static const DeviceCalls *outputCalls;
static int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context) { (void)context; assert(!strcmp(name, "soundoutputs") && permissions == 0666); outputCalls = calls; return 0; }
static const char *openHelper(uint32_t channel);
static void *helperTakes(void);
static void givePiece(uint32_t byteCount);
static const char *helperTrouble(void) { return NULL; }
static void closeHelper(void);
void wakeSound(void);
#define SPEAKER_PIECE 512u
static volatile int speakerIsThere, speakerIsWanted;
static struct { int keepsTime; } ownThread, *const currentThread = &ownThread;
static int32_t speakerPiece[SPEAKER_PIECE];
static uint32_t speakerRoom;
static int32_t *speakerTakes(void);
static void givePieceToSpeaker(void);
static uint32_t readDevice(PhysicalAddress address);
static void writeDevice(PhysicalAddress address, uint32_t value);
static uint64_t physicalAddress(const void *memory) { return (uintptr_t)memory; }
static void (*interrupt)(void);
static void handleInterrupt(uint32_t number, void (*handler)(void)) { assert(number == 626); interrupt = handler; }
static const void *readDeviceTree(const char *path, const char *name, uint32_t *length) { (void)path; *length = 1; return name; }
static void sleepMilliseconds(uint32_t milliseconds);
static void sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime);
static void wakeSleepers(const void *channel) { (void)channel; }
static jmp_buf ended;
static void startKernelProcess(const char *name, void (*body)(void)) { (void)name; (void)body; }
int playSound(UserAddress address, uint32_t byteCount, int goesOn);
void startSound(void);
#include "../X51/Kernel/AppleSilicon/Sound.c"

static struct { PhysicalAddress address; uint32_t value; } registers[128];
static uint32_t registerCount;
static uint32_t *at(PhysicalAddress address) {
    for (uint32_t index = 0; index < registerCount; index++) if (registers[index].address == address) return &registers[index].value;
    assert(registerCount < 128);
    registers[registerCount].address = address;
    return &registers[registerCount++].value;
}

static uint32_t pieces[4], pieceCount, words[4], wordCount, reportWords, causes, dmaRuns;
static uint32_t sent[8], sentCount;
static uint8_t amplifier[256];
static int amplifierIsGone;
#define HEARD_LIMIT 400000
static int32_t heard[HEARD_LIMIT];
static uint32_t heardCount;
static int isPlaying(void) { return amplifier[2] == 0x0C; }
static int clocksRun(void) { return *at(OSCILLATOR) >> 31 && *at(STREAM_CLOCK) & 1 && *at(STREAM_FRAMES) & 1 && *at(STREAM_BITS) & 1 && dmaRuns; }

static uint32_t readDevice(PhysicalAddress address) {
    if (address == DMA_PIECES) return pieceCount == 4 ? QUEUE_FULL : pieceCount ? 0 : QUEUE_EMPTY;
    if (address == DMA_REPORTS) return reportWords ? 0 : QUEUE_EMPTY;
    if (address == DMA_TAKE_REPORT) { assert(reportWords); reportWords--; return 0; }
    if (address == DMA_CAUSES) return causes;
    return *at(address);
}
static void writeDevice(PhysicalAddress address, uint32_t value) {
    if (address == DMA_CAUSES) { causes &= ~value; return; }
    if (address == DMA_START) { assert(value == 1 && pieceCount == 4); dmaRuns = 1; return; }
    if (address == DMA_STOP) { assert(value == 1 && !isPlaying()); dmaRuns = 0; return; }
    if (address == DMA_CONTROL && value) { pieceCount = wordCount = reportWords = 0; return; }
    if (address == DMA_ADD_PIECE) {
        words[wordCount++] = value;
        if (wordCount < 4) return;
        wordCount = 0;
        assert(pieceCount < 4 && !words[1] && words[2] == 2048 && words[0] >= SAMPLES_SEEN_AT && words[0] + words[2] <= SAMPLES_SEEN_AT + DEVICE_PAGE);
        for (uint32_t index = 0; index < pieceCount; index++) assert(pieces[index] != words[0]);     // never written while it is played
        pieces[pieceCount++] = words[0];
        return;
    }
    if (address == BUS_CONTROL && value & CONTROL_FORGETS) sentCount = 0;
    if (address == BUS_STATE) { *at(address) &= ~value; return; }
    if (address == BUS_SEND) {
        assert(sentCount < 8);
        sent[sentCount++] = value;
        if (!(value & SEND_ENDS)) return;
        assert(sent[0] == (SEND_BEGINS | 0x62) && *at(SPEAKER_PIN) & 1);
        *at(BUS_STATE) |= STATE_IS_OVER | (amplifierIsGone ? STATE_REFUSED : 0);
        if (!amplifierIsGone) for (uint32_t index = 2; index < sentCount; index++) amplifier[(sent[1] + index - 2) & 255] = (uint8_t)sent[index];
        if (isPlaying()) assert(clocksRun());
        return;
    }
    if (address >> 12 == 0x23B700) value = (value & ~0xF0u) | (value & 15) << 4;
    *at(address) = value;
    if (isPlaying()) assert(clocksRun());       // it loses its clock only when it rests
}

static void playPiece(void) {       // as long as one lasts, 12 ms
    if (!dmaRuns) return;
    assert(pieceCount);
    const int32_t *piece = samples[(pieces[0] - SAMPLES_SEEN_AT) / 2048];
    for (int index = 0; index < 512; index++) {
        assert(piece[index] <= 0x7FFFFF && piece[index] >= -0x7FFFFF);
        assert(heardCount < HEARD_LIMIT);
        if (isPlaying()) heard[heardCount++] = piece[index]; else assert(!piece[index]);     // nothing gets lost while it wakes
    }
    memmove(pieces, pieces + 1, --pieceCount * sizeof *pieces);
    reportWords += 4;
    causes |= CAUSE_PIECE;
    interrupt();
}

// The other way: a monitor that plays a piece every 12 ms and has four at once
static uint32_t helperRoom[HELPER_PIECES][HELPER_PIECE_BYTES / 4], helperNext, helperWaits, helperOldest, helperChannel, helperBytes, leaveAfter;
static const char *openHelper(uint32_t channel) { helperChannel = channel; helperNext = helperWaits = helperOldest = 0; return NULL; }
static void *helperTakes(void) { assert(helperChannel && !dmaRuns); return helperWaits < 4 ? helperRoom[helperNext] : NULL; }
static void givePiece(uint32_t byteCount) { helperBytes = byteCount; helperWaits++; helperNext = (helperNext + 1) % HELPER_PIECES; }
static void closeHelper(void) { helperChannel = helperWaits = 0; }
static void playOnScreen(MonitorSound *screen) {
    screen->runs = screen->isWanted && screen->isThere;
    if (!screen->runs || !helperWaits) return;
    assert(helperBytes == (screen->bits == 16 ? 2048 : 4096));
    const uint32_t *piece = helperRoom[helperOldest];
    for (int index = 0; index < 512; index++) {
        uint32_t left = screen->bits == 16 ? piece[index] & 0xFFFF : piece[2 * index], right = screen->bits == 16 ? piece[index] >> 16 : piece[2 * index + 1];
        assert(left == right && heardCount < HEARD_LIMIT);
        heard[heardCount++] = screen->bits == 16 ? (int16_t)left * 256 : (int32_t)left;
    }
    helperOldest = (helperOldest + 1) % HELPER_PIECES;
    helperWaits--;
    if (leaveAfter && !--leaveAfter) screen->isThere = 0;
}
static int32_t *speakerTakes(void) { assert(speakerIsThere && speakerIsWanted && !dmaRuns && !helperChannel); return speakerRoom ? speakerPiece : NULL; }
static void givePieceToSpeaker(void) { speakerRoom--; for (int index = 0; index < 512; index++) heard[heardCount++] = speakerPiece[index]; }
static void sleepMilliseconds(uint32_t milliseconds) { static uint32_t slept; for (slept += milliseconds; slept >= 12; slept -= 12) { speakerRoom = 1; playPiece(); playOnScreen(&hdmiSound); playOnScreen(&thunderboltSound); } }
static const char *outputsAre(void) {
    static char text[64];
    uint32_t position = 0, length = 0;
    for (int count; (count = outputCalls->read(NULL, &(DeviceRequest){ (uint8_t *)text + length, 5, &position, 0 }));) length += (uint32_t)count;
    text[length] = 0;
    return text;
}
static int choose(const char *name) { uint32_t position = 0; return outputCalls->write(NULL, &(DeviceRequest){ (uint8_t *)name, (uint32_t)strlen(name), &position, 0 }); }

static uint8_t bytes[X51_LONGEST_SOUND];
static double wave(uint32_t index, double hertz) { return 12000 * sin(2 * M_PI * hertz * index / 22050); }
static void put(uint32_t index, int value) { bytes[2 * index] = (uint8_t)(value >> 8); bytes[2 * index + 1] = (uint8_t)value; }
static uint32_t firstHeard(void) { uint32_t first = 0; while (first < heardCount && !heard[first]) first++; return first; }
static double worst(uint32_t first, uint32_t count, double hertz, uint32_t offset) {     // how far it is from that wave, in samples of 16 bits
    double most = 0;
    for (uint32_t index = 32; index < 2 * count - 32; index++) most = fmax(most, fabs(heard[first + index] / 256.0 - 12000 * sin(2 * M_PI * hertz * (index + 2 * offset) / 44100)));
    return most;
}

static int step;
static uint32_t added;
static void hearWave(uint32_t count, double hertz, const char *where, double most) {
    double far = 1e9;
    uint32_t first = firstHeard();
    for (uint32_t try = first < 20 ? 0 : first - 20; try <= first + 20; try++) far = fmin(far, worst(try, count, hertz, 0));
    printf("%s: at most %.1f of 12000 off\n", where, far);
    assert(far < most);
    heardCount = 0;
}
static void sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime) {      // the process sleeps: others have their turn
    (void)channel; (void)isInterruptible; (void)wakeTime;
    if (step == 8) longjmp(ended, 1);
    if (isWanted) {
        if (step == 2 && added < 100) { // a program that adds a 43rd of a second each time that has passed
            for (uint32_t index = 0; index < 512; index++) put(index, (int)lround(wave(added * 512 + index, 700)));
            assert(playSound((UserAddress)bytes, 1024, 1) == 1024);
            added++;
            playPiece();
        }
        playPiece();
        return;
    }
    assert(!isPlaying() && !dmaRuns && !(*at(OSCILLATOR) >> 31));       // all of it rests
    switch (step++) {
    case 0:
        assert(playSound((UserAddress)bytes, 3, 0) == -X51ErrorInvalid && playSound((UserAddress)bytes, 65538, 0) == -X51ErrorInvalid && !isWanted);
        for (uint32_t index = 0; index < 20000; index++) put(index, (int)lround(wave(index, 1000)));
        assert(playSound((UserAddress)bytes, 40000, 0) == 40000 && isWanted);
        return;
    case 1: {
        uint32_t first = firstHeard() - 1;      // the wave begins with 0
        while (first % 2) first--;
        double far = 1e9;
        for (uint32_t try = first < 20 ? 0 : first - 20; try <= first + 20; try++) far = fmin(far, worst(try, 20000, 1000, 0));
        printf("a sound by itself: at most %.1f of 12000 off\n", far);
        assert(far < 4);
        assert(heardCount > 40000 + 44100 && heardCount < 40000 + 3 * 44100);  // silence, and then rest
        heardCount = 0;
        for (uint32_t index = 0; index < 512; index++) put(index, 0);
        assert(playSound((UserAddress)bytes, 2, 1) == 2);
        return;
    }
    case 2: {
        double far = 1e9;
        uint32_t first = firstHeard();
        for (uint32_t try = first < 20 ? 0 : first - 20; try <= first + 20; try++) far = fmin(far, worst(try, 100 * 512, 700, 0));
        printf("one that goes on: at most %.1f of 12000 off\n", far);
        assert(added == 100 && far < 4);        // no gap and nothing twice
        heardCount = 0;
        for (uint32_t index = 0; index < 20000; index++) put(index, 30000);
        assert(playSound((UserAddress)bytes, 40000, 1) == 40000 && goingCount == GOING_MOST);       // the rest would be too late
        assert(playSound((UserAddress)bytes, 2000, 1) == 2000 && goingCount == GOING_CUSHION);
        assert(playSound((UserAddress)bytes, 4000, 0) == 4000);          // both together are too loud: limited, not turned round
        return;
    }
    case 3:
        for (uint32_t index = 100; index < 2500; index++) assert(heard[firstHeard() + index] > 0x700000);
        heardCount = 0;
        assert(!strcmp(outputsAre(), "*Computer\n") && choose("Radio") == -X51ErrorInvalid && choose("HDMI\n") == 5 && !strcmp(outputsAre(), "*Computer\n"));     // not there yet
        hdmiSound.bits = 24;
        hdmiSound.isThere = 1;
        assert(!strcmp(outputsAre(), "Computer\n*HDMI\n"));
        for (uint32_t index = 0; index < 20000; index++) put(index, (int)lround(wave(index, 1000)));
        assert(playSound((UserAddress)bytes, 40000, 0) == 40000);
        return;
    case 4:
        assert(!hdmiSound.runs && !hdmiSound.isWanted && !(*at(POWER_HDMI) & 15));
        hearWave(20000, 1000, "HDMI with 24 bits", 4);
        thunderboltSound = (MonitorSound){ .bits = 16, .isThere = 1 };
        assert(choose("Thunderbolt") == 11 && !strcmp(outputsAre(), "Computer\nHDMI\n*Thunderbolt\n"));
        assert(playSound((UserAddress)bytes, 40000, 0) == 40000);
        return;
    case 5:
        hearWave(20000, 1000, "Thunderbolt with 16 bits", 4);
        leaveAfter = 10;                        // it is unplugged while it plays: the rest comes from the loudspeaker
        assert(playSound((UserAddress)bytes, 40000, 0) == 40000);
        return;
    case 6:
        assert(!strcmp(outputsAre(), "*Computer\nHDMI\n") && heardCount > 40000);
        thunderboltSound.isThere = 1;           // back again, and still the one that was chosen
        assert(!strcmp(outputsAre(), "Computer\nHDMI\n*Thunderbolt\n"));
        thunderboltSound.isThere = hdmiSound.isThere = 0;
        speakerIsThere = 1;                     // a display with loudspeakers on USB is there under the same name
        assert(!strcmp(outputsAre(), "Computer\n*Thunderbolt\n"));
        heardCount = 0;
        assert(playSound((UserAddress)bytes, 40000, 0) == 40000);
        return;
    case 7:
        assert(!speakerIsWanted);
        hearWave(20000, 1000, "a display's loudspeakers on USB", 4);
        speakerIsThere = 0;
        amplifierIsGone = 1;
        assert(playSound((UserAddress)bytes, 2, 0) == 2);
        return;
    default: assert(0);
    }
}

int main(void) {
    // The oscillator's numbers, from what it does: 159 and a part of twice 900 MHz over the rate.
    uint32_t state = 0x7FF, cycle = 2047;
    for (; cycle && state != OSCILLATOR_DIVISOR >> 2; cycle--) state = state & 1 ? state >> 1 ^ 0xA01 >> 1 : state >> 1;
    uint64_t more = OSCILLATOR_MORE, all = more + (0x100000000ull - OSCILLATOR_LESS), divisor = ((uint64_t)(cycle + 1 + 2) << 2) | (OSCILLATOR_DIVISOR & 3);
    printf("oscillator: divisor %llu, %.3f a second\n", divisor, 1.8e9 / ((double)divisor + (double)more / (double)all) / 256);
    assert(divisor == 159 && 1800000000ull * all == 11289600ull * (divisor * all + more));

    assert(playSound((UserAddress)bytes, 2, 0) == -X51ErrorDevice);     // not ready yet
    amplifier[2] = 0x0E;
    if (!setjmp(ended)) runSound();
    assert(step == 8 && !isThere && playSound((UserAddress)bytes, 2, 0) == -X51ErrorDevice);
    assert(amplifier[3] == 14 && amplifier[0x0A] == 0x26 && amplifier[0x0C] == 0x1A && amplifier[0x1D] == 6);
    puts("right");
}
