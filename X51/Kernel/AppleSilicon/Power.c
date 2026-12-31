// What the Mac's small chip for power and temperatures (Apple calls it SMC) switches for X51: the Wi-Fi's power. A processor of
// its own runs Apple's firmware there. It keeps everything under names of four letters, and a letter to it says which to change.
//
// How it is talked to is from m1n1 (src/smc and rtkit; MIT licence, The Asahi Linux Contributors).
#include "Peripherals.h"

#define FIRMWARE                0x23E400000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)
#define OWN_MEMORY              0x23FE00000             // which it shares: a megabyte
#define OWN_MEMORY_SIZE         0x100000u

enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8, PostKeys = 0x20 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, ReportsStart = 8, ReportsMore = 12 };
enum { KeyWrite = 0x11, KeysOpen = 0x17, KeyNotice = 0x18 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define NEWEST_VERSION          12u
#define OLDEST_VERSION          11u
#define POWER_ON                0x20u
#define POWER_WAKES             0x220u
#define POWER_QUIET             0x10u
#define PATIENCE_MILLISECONDS   1000u

#define KEY(a, b, c, d)         ((uint32_t)(a) << 24 | (b) << 16 | (c) << 8 | (d))
#define RADIO_POWER             KEY('g', 'P', '0', 'd')     // its thirteenth pin
#define PIN_IS_HIGH             0x800001u

static uint32_t firmwarePower, ownPower, posts;
static int isSaid, hasFailed, hasAnswer;    // isSaid: all posts there are
static PhysicalAddress keyMemory;           // where the value of a key goes
static uint64_t answer;

static void fail(const char *why) { if (!hasFailed) kernelPrint("Power: %s\n", why); hasFailed = 1; }

static void sendLetter(uint32_t post, uint64_t letter) {
    for (uint32_t waited = 0; readDevice(LETTERS_OUT_STATE) & LETTERS_FULL; waited++) {
        if (hasFailed || waited == PATIENCE_MILLISECONDS) { fail("the chip takes no letters"); return; }
        sleepMilliseconds(1);
    }
    writeDeviceWide(LETTERS_OUT, letter);
    writeDeviceWide(LETTERS_OUT + 8, post);
}

static void answerManager(uint64_t letter) {
    static const uint8_t wanted[] = { PostDebug, PostCrashes, PostLog, PostReports, PostSystemLog };
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello: {
        uint32_t version = low >> 16 < NEWEST_VERSION ? low >> 16 : NEWEST_VERSION;
        if ((low & 0xFFFF) > NEWEST_VERSION || version < OLDEST_VERSION) { fail("the chip speaks another version"); return; }
        sendLetter(PostManager, LETTER(ManagerHelloToo) | version << 16 | version);
        break;
    }
    case ManagerPosts: {
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0) posts = low;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        for (uint32_t index = 0; index < sizeof wanted; index++) if (posts >> wanted[index] & 1) sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)wanted[index] << 32 | 2);
        isSaid = 1;
        break;
    }
    case ManagerPowerIs: firmwarePower = low & 0xFFFF; break;
    case ManagerOwnPower: ownPower = low & 0xFFFF; break;
    default: break;
    }
}

static void takeLetters(void) {
    while (!hasFailed && !(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = readDeviceWide(LETTERS_IN);
        uint32_t post = (uint32_t)readDeviceWide(LETTERS_IN + 8) & 0xFF, kind = letter >> 52 & 0xFF;
        if (post == PostManager) answerManager(letter);
        else if (post == PostKeys && !keyMemory) {
            if (letter < OWN_MEMORY || letter > OWN_MEMORY + OWN_MEMORY_SIZE - 256) fail("the chip's memory is not where it should be");
            else keyMemory = letter;
        }
        else if (post == PostKeys) { if ((letter & 0xFF) != KeyNotice) { answer = letter; hasAnswer = 1; } }
        else if (post <= PostReports && kind == WantsMemory && !(letter & 0x3FFFFFFFFFFull)) fail("the chip has no memory of its own");
        else if ((post == PostLog && kind == LogLine) || (post == PostReports && (kind == ReportsStart || kind == ReportsMore))) sendLetter(post, letter);      // read
    }
}

// Takes letters until `*is` is `wanted`.
static int waitFor(const uint32_t *is, uint32_t wanted, const char *what) {
    for (uint32_t waited = 0; *is != wanted; waited++) {
        takeLetters();
        if (*is == wanted) break;
        if (waited == PATIENCE_MILLISECONDS) fail(what);
        if (hasFailed) return 0;
        sleepMilliseconds(1);
    }
    return !hasFailed;
}

static int writeKey(uint32_t key, uint32_t value) {
    static uint32_t number;
    writeDevice(keyMemory, value);
    hasAnswer = 0;
    number = number % 15 + 1;           // 0 was the first letter's
    sendLetter(PostKeys, (uint64_t)key << 32 | 4u << 16 | number << 12 | KeyWrite);
    if (!waitFor((const uint32_t *)&hasAnswer, 1, "the chip does not answer")) return 0;
    if ((answer >> 12 & 15) == number && !(answer & 0xFF)) return 1;
    kernelPrint("Power: %x was not changed: %x\n", key, (unsigned)answer);
    return 0;
}

int giveRadioPower(void) {
    firmwarePower = ownPower = posts = 0;
    isSaid = hasFailed = 0;
    keyMemory = 0;
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) | FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_WAKES);
    if (!waitFor((const uint32_t *)&isSaid, 1, "the chip does not wake") || !waitFor(&firmwarePower, POWER_ON, "the chip does not start")) return 0;
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
    sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)PostKeys << 32 | 2);
    sendLetter(PostKeys, KeysOpen);
    for (uint32_t waited = 0; !keyMemory; waited++) {
        takeLetters();
        if (waited == PATIENCE_MILLISECONDS) fail("the chip does not open its keys");
        if (hasFailed) return 0;
        sleepMilliseconds(1);
    }
    int isOn = writeKey(RADIO_POWER, PIN_IS_HIGH);
    // It goes on by itself, and nobody has to take its letters.
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_QUIET);
    if (waitFor(&ownPower, POWER_QUIET, "the chip does not let go")) {
        sendLetter(PostManager, LETTER(ManagerPower) | POWER_QUIET);
        waitFor(&firmwarePower, POWER_QUIET, "the chip does not become quiet");
    }
    return isOn;
}
