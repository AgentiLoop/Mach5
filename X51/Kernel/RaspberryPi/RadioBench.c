// A Wi-Fi chip that is only made up, for the test bench: QEMU has none like the Pi's. It has the parts
// Radio.c looks for, checks the program it is given, and knows two networks: "Bench", with the
// password "correct horse", and "Open". Behind both is the bench's own Ethernet.
// Joining "Mute", which is open, makes the chip fall silent the first time, until it is started again.
#include "Radio.h"

#if defined HAS_RADIO && !defined RADIO_ADDRESS

#define COMMON 0x18000000u
#define PROCESSOR 0x18002000u
#define BUS 0x18003000u
#define PROCESSOR_CONTROL 0x18102000u
#define AIR_CONTROL 0x18101000u
#define LIST 0x18110000u
#define MEMORY 0x198000u
#define BANKS 12u
#define MEMORY_BYTES (BANKS * 65536u)
#define ANSWER_LIMIT 32u

static uint8_t *memory;
static uint8_t windowBytes[3], clock, functions;
static uint32_t bank, beginning, processorSettings, processorReset, airSettings, airReset;
static int isRunning, isJoined, isPending;
static struct { uint32_t length; uint8_t bytes[2048]; } *answers;
static uint32_t firstAnswer, answerCount, answerPlace;
static uint8_t taken[2048], number, sentNumber;
static uint32_t takenCount;
static char password[65];
static uint8_t givenAddress[6];
static uint32_t wsec, supplicant, wpa;
static int isMute, wasMute;

int startRadioBus(void) {
    if (!memory) memory = allocatePageRow(MEMORY_BYTES / PAGE_SIZE);
    if (!answers) answers = allocatePageRow((ANSWER_LIMIT * sizeof *answers + PAGE_SIZE - 1) / PAGE_SIZE);
    isMute = isRunning = isJoined = isPending = 0;
    firstAnswer = answerCount = answerPlace = takenCount = 0;
    number = sentNumber = clock = functions = 0;
    memset(givenAddress, 0, sizeof givenAddress);
    processorReset = airReset = 1;
    return memory && answers ? 0 : -X51ErrorOutOfMemory;
}

static uint32_t windowStart(void) { return (uint32_t)windowBytes[0] << 8 | (uint32_t)windowBytes[1] << 16 | (uint32_t)windowBytes[2] << 24; }

static void put(uint32_t channel, const void *head, uint32_t headLength, const void *bytes, uint32_t length) {
    if (answerCount == ANSWER_LIMIT || isMute) return;
    uint32_t place = (firstAnswer + answerCount++) % ANSWER_LIMIT, whole = 12 + headLength + length;
    uint8_t *to = answers[place].bytes;
    memset(to, 0, sizeof answers[place].bytes);
    to[0] = (uint8_t)whole; to[1] = (uint8_t)(whole >> 8); to[2] = (uint8_t)~whole; to[3] = (uint8_t)(~whole >> 8);
    to[4] = number++; to[5] = (uint8_t)channel; to[7] = 12; to[9] = (uint8_t)(sentNumber + 20);
    memcpy(to + 12, head, headLength);
    memcpy(to + 12 + headLength, bytes, length);
    answers[place].length = whole;
}

static void tell(uint32_t kind, uint32_t flags, uint32_t status, uint32_t reason, const void *bytes, uint32_t length) {
    static uint8_t event[1024];
    static const uint8_t head[4] = { 0x20 };
    memset(event, 0, sizeof event);
    event[12] = 0x88; event[13] = 0x6C;
    event[27] = (uint8_t)flags; event[31] = (uint8_t)kind; event[35] = (uint8_t)status; event[39] = (uint8_t)reason;
    if (length) memcpy(event + 72, bytes, length);
    put(1, head, 4, event, 72 + length);
}

static void tellFound(const char *name, int signal, int isSecret, uint32_t channel) {
    uint8_t found[12 + 128];
    memset(found, 0, sizeof found);
    found[10] = 1;
    uint8_t *station = found + 12;
    station[16] = isSecret ? 0x11 : 1;
    station[18] = (uint8_t)strlen(name);
    memcpy(station + 19, name, strlen(name));
    station[72] = (uint8_t)channel;
    station[78] = (uint8_t)signal; station[79] = (uint8_t)(signal >> 8);
    tell(69, 0, 8, 0, found, sizeof found);
}

static void join(const char *name) {
    int isBench = strcmp(name, "Bench") == 0, isOpen = strcmp(name, "Open") == 0 || strcmp(name, "Mute") == 0;
    if (!isBench && !isOpen) { tell(0, 0, 3, 0, NULL, 0); return; }
    if (isBench != (wsec == 4 && supplicant == 1 && wpa == 0x80)) { tell(0, 0, 1, 0, NULL, 0); return; }
    tell(0, 0, 0, 0, NULL, 0);
    tell(16, 1, 0, 0, NULL, 0);
    if (isOpen) { isJoined = 1; if (strcmp(name, "Mute") == 0 && !wasMute) isMute = wasMute = 1; return; }
    isJoined = strcmp(password, "correct horse") == 0;
    if (isJoined) tell(46, 0, 6, 0, NULL, 0);
    else { tell(46, 0, 8, 15, NULL, 0); tell(16, 0, 0, 0, NULL, 0); }
}

static void obey(uint8_t *message) {
    uint32_t *head = (uint32_t *)message, command = head[0], length = head[1];
    const char *name = (const char *)(message + 16);
    head[3] = 0;
    if (command == 262 || command == 263) {
        const uint8_t *value = message + 16 + strlen(name) + 1;
        uint32_t word;
        memcpy(&word, value, 4);
        if (strcmp(name, "wsec") == 0) wsec = word;
        else if (strcmp(name, "sup_wpa") == 0) supplicant = word;
        else if (strcmp(name, "wpa_auth") == 0) wpa = word;
        else if (strcmp(name, "ver") == 0) copyText((char *)message + 16, "a chip that is only made up\n", 64);
        else if (strcmp(name, "cur_etheraddr") == 0) memcpy(message + 16, givenAddress, 6);
        else if (strcmp(name, "chanspec") == 0) { word = 0xE12A; memcpy(message + 16, &word, 4); }     // 5 GHz, 80 MHz around 42, of which the second 20
        else if (strcmp(name, "escan") == 0) { put(0, message, 16, message + 16, length); tellFound("Bench", -61, 1, 11); tellFound("Open", -70, 0, 6); tellFound("Mute", -80, 0, 6); tellFound("Bench", -48, 1, 1); tell(69, 0, 0, 0, NULL, 0); return; }
        else if (strcmp(name, "clmload") && strcmp(name, "bus:txglom") && strcmp(name, "roam_off") && strcmp(name, "join_pref") && strcmp(name, "join") && strcmp(name, "event_msgs")) head[3] = (uint32_t)-23;
    }
    if (command == 12) *(uint32_t *)(message + 16) = 866;      // halves of a megabit
    if (command == 127) *(int32_t *)(message + 16) = -48;
    if (command == 268) { memset(password, 0, sizeof password); memcpy(password, message + 20, message[16] < 64 ? message[16] : 64); }
    put(0, message, 16, message + 16, length);
    if (command == 26) join((const char *)message + 20);
    if (command == 263 && strcmp(name, "join") == 0) join(name + 5 + 4);
    if (command == 52) { isJoined = 0; tell(16, 0, 0, 0, NULL, 0); }
}

static void takeSent(const uint8_t *bytes, uint32_t count) {
    if (takenCount + count > sizeof taken) panic("the bench's radio was sent too much");
    memcpy(taken + takenCount, bytes, count);
    takenCount += count;
    uint32_t length = taken[0] | (uint32_t)taken[1] << 8;
    if (takenCount < length) return;
    if ((length ^ (taken[2] | (uint32_t)taken[3] << 8)) != 0xFFFF || taken[4] != sentNumber) panic("the bench's radio was sent a damaged head");
    takenCount = 0;
    sentNumber++;
    if (taken[5] == 0) obey(taken + taken[7]);
    else if (isJoined) sendEthernetFrame(taken + taken[7] + 4, length - taken[7] - 4);
}

// The program has to be there, and its settings behind it.
static void beginProgram(void) {
    uint32_t check = *(uint32_t *)(memory + MEMORY_BYTES - 4), words = check & 0xFFFF;
    if ((check >> 16 ^ words) != 0xFFFF || beginning != *(uint32_t *)memory || memcmp(memory + MEMORY_BYTES - 4 - words * 4, "NVRAM", 5) != 0) panic("the bench's radio was given a damaged program");
    const char *address = (const char *)memory + MEMORY_BYTES - 4 - words * 4;
    while (*address && memcmp(address, "macaddr=", 8) != 0) address += strlen(address) + 1;
    for (int index = 0; index < 12; index++) {
        char letter = address[8 + index / 2 * 3 + index % 2];
        givenAddress[index / 2] = (uint8_t)(givenAddress[index / 2] << 4 | (letter >= 'a' ? letter - 'a' + 10 : letter - '0'));
    }
    if (strlen(address) != 25) panic("the bench's radio was given a damaged address");
    isRunning = 1;
}

static uint32_t readWord(uint32_t address) {
    static const uint32_t list[] = {
        0x00080001, 0x00000001, COMMON | 5, 0x00083E01, 0x00000001, PROCESSOR | 5, PROCESSOR_CONTROL | 0xC5, 0x00082901, 0x00000001, BUS | 5,
        0x00081201, 0x00000001, 0x18001005, AIR_CONTROL | 0xC5, 0xF
    };
    if (address >= MEMORY && address < MEMORY + MEMORY_BYTES) return *(uint32_t *)(memory + (address - MEMORY));
    if (address >= LIST && address < LIST + sizeof list) return list[(address - LIST) / 4];
    switch (address) {
    case COMMON: return 0x15264345;
    case COMMON + 0xFC: return LIST;
    case PROCESSOR + 4: return BANKS;
    case PROCESSOR + 0x44: return bank < BANKS ? 7 : 0;
    case PROCESSOR_CONTROL + 0x408: return processorSettings;
    case PROCESSOR_CONTROL + 0x800: return processorReset;
    case AIR_CONTROL + 0x408: return airSettings;
    case AIR_CONTROL + 0x800: return airReset;
    case BUS + 0x20: return isPending || answerCount ? 0x40 : 0;
    default: return 0;
    }
}

static void writeWord(uint32_t address, uint32_t value) {
    if (address >= MEMORY && address < MEMORY + MEMORY_BYTES) { *(uint32_t *)(memory + (address - MEMORY)) = value; return; }
    switch (address) {
    case 0: beginning = value; break;
    case PROCESSOR + 0x40: bank = value; break;
    case PROCESSOR_CONTROL + 0x408: processorSettings = value; if (!processorReset && value == 1) beginProgram(); break;
    case PROCESSOR_CONTROL + 0x800: processorReset = value; break;
    case AIR_CONTROL + 0x408: airSettings = value; break;
    case AIR_CONTROL + 0x800: airReset = value; break;
    default: break;
    }
}

int readRadioByte(uint32_t function, uint32_t address) {
    static uint8_t frame[2048];
    static const uint8_t head[4] = { 0x20 };
    if (function == RadioBus && address == 3) return functions & (isRunning ? 6 : 2);
    if (function == RadioBus && address == 5) {
        for (uint32_t length; isJoined && answerCount < ANSWER_LIMIT / 2 && (length = receiveEthernetFrame(frame));) put(2, head, 4, frame, length);
        return answerCount ? 4 : 0;
    }
    if (function == RadioInside && address == 0x1000E) return clock | 0x40 | (isRunning ? 0x80 : 0);
    return 0;
}

int writeRadioByte(uint32_t function, uint32_t address, uint32_t value) {
    if (function == RadioBus && address == 2) functions = (uint8_t)value;
    if (function == RadioInside && address >= 0x1000A && address <= 0x1000C) windowBytes[address - 0x1000A] = (uint8_t)value;
    if (function == RadioInside && address == 0x1000E) clock = (uint8_t)value;
    return 0;
}

int moveRadioBytes(uint32_t function, int isWrite, uint32_t address, int goesOn, void *bytes, uint32_t count) {
    if (count & 3 || (uintptr_t)bytes & 3) panic("the bench's radio moves whole words");
    if (function == RadioInside) {
        uint32_t place = windowStart() + (address & 0x7FFF), *words = bytes;
        if (!goesOn || (address & 0x7FFF) + count > 0x8000) panic("the bench's radio was used beyond its window");
        for (uint32_t index = 0; index < count / 4; index++) { if (isWrite) writeWord(place + index * 4, words[index]); else words[index] = readWord(place + index * 4); }
        return 0;
    }
    if (isWrite) { takeSent(bytes, count); return 0; }
    memset(bytes, 0, count);
    if (!answerCount) return 0;
    uint32_t length = answers[firstAnswer].length, left = length - answerPlace;
    memcpy(bytes, answers[firstAnswer].bytes + answerPlace, count < left ? count : left);
    answerPlace += count;
    if (answerPlace >= length) { answerPlace = 0; firstAnswer = (firstAnswer + 1) % ANSWER_LIMIT; answerCount--; }
    return 0;
}

#endif
