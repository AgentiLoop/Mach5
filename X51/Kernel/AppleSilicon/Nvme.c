// The Mac's own drive. A processor of its own (Apple calls it ANS) runs the firmware for it, which iBoot has loaded; this wakes
// it, and then the drive is an NVMe one with a few habits of Apple's: a command is started by writing its number, and beside
// each is a second description, of the memory it may use. The firmware's own memory has to be let through another gate (SART).
//
// How it is talked to is from m1n1 (src/nvme, sart, rtkit and asc; MIT licence, The Asahi Linux Contributors).
//
// macOS is on it, so X51 writes only where letDriveBeWritten has allowed it, which is what Volume.c found to be X51's own. /dev/drive
// has all of its blocks, for the superuser, and only to read.
#include "Peripherals.h"
#include "DriverKernel.h"

int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context);      // Drivers.c
int volumeIsMounted(void);                                                                                 // Files.c

#define DRIVE_POWER             0x23B7003F0
#define POWER_RESETS            (1u << 31)
#define POWER_IS_KEPT_OFF       (1u << 10)      // nobody reaches it meanwhile
#define DRIVE_LINK_POWER        0x23B700418     // needs the one before
#define FIRMWARE                0x277400000
#define FIRMWARE_CONTROL        (FIRMWARE + 0x44)
#define FIRMWARE_RUNS           0x10u
#define LETTERS_OUT_STATE       (FIRMWARE + 0x8110)     // for the firmware
#define LETTERS_IN_STATE        (FIRMWARE + 0x8114)     // from it
#define LETTERS_FULL            0x10000u
#define LETTERS_EMPTY           0x20000u
#define LETTERS_OUT             (FIRMWARE + 0x8800)
#define LETTERS_IN              (FIRMWARE + 0x8830)
#define GATE                    0x27BC50000     // 16 places: how many pages and what is allowed, and from 0x40 on where
#define GATE_PLACES             16u
#define GATE_ALLOWS_ALL         (0xFFu << 24)

#define DRIVE                   0x27BCC0000
#define DRIVE_INTERRUPT         590u
#define DRIVE_CONTROL           (DRIVE + 0x14)
#define CONTROL_ON              1u
#define CONTROL_ENDS            (1u << 14)
#define CONTROL_END_BITS        (3u << 14)
#define DRIVE_STATE             (DRIVE + 0x1C)
#define STATE_READY             1u
#define STATE_END_BITS          (3u << 2)
#define STATE_ENDED             (2u << 2)
#define OWN_LENGTHS             (DRIVE + 0x24)
#define OWN_COMMANDS            (DRIVE + 0x28)
#define OWN_ANSWERS             (DRIVE + 0x30)
#define OWN_ANSWERS_READ        (DRIVE + 0x1004)
#define ANSWERS_READ            (DRIVE + 0x100C)
#define MOST_AT_ONCE            (DRIVE + 0x1210)
#define FIRMWARE_STATE          (DRIVE + 0x1300)
#define FIRMWARE_IS_READY       0xDE71CE55u
#define START_BY_NUMBER         (DRIVE + 0x24908)
#define OWN_START               (DRIVE + 0x2490C)
#define START                   (DRIVE + 0x24910)
#define USES_COUNT              (DRIVE + 0x28100)
#define OWN_USES                (DRIVE + 0x28108)
#define USES                    (DRIVE + 0x28110)
#define USE_IS_OVER             (DRIVE + 0x28118)
#define USE_STATE               (DRIVE + 0x29120)

#define DEVICE_PAGE             0x4000u
#define DEVICE_PAGE_ORDER       2u
#define DRIVE_BLOCK             4096u
#define TRANSFER_ORDER          5u
#define LONGEST_TRANSFER        ((PAGE_SIZE << TRANSFER_ORDER) / DRIVE_BLOCK)
#define PATIENCE_MILLISECONDS   5000u

static int hasFailed, isRunning;
static uint32_t blockLimit, longestTransfer = LONGEST_TRANSFER;     // of the drive, in blocks

static uint64_t readWide(PhysicalAddress address) { uint64_t value = *(volatile uint64_t *)kernelAddress(address); __asm__ volatile("dsb sy" ::: "memory"); return value; }
static void writeWide(PhysicalAddress address, uint64_t value) { __asm__ volatile("dsb sy" ::: "memory"); *(volatile uint64_t *)kernelAddress(address) = value; }
static void writeHalves(PhysicalAddress address, uint64_t value) { writeDevice(address, (uint32_t)value); writeDevice(address + 4, (uint32_t)(value >> 32)); }
static int waitForDevice(PhysicalAddress address, uint32_t bits, uint32_t wanted) {
    for (uint32_t waited = 0; (readDevice(address) & bits) != wanted; waited++) {
        if (hasFailed || waited == PATIENCE_MILLISECONDS) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}

// MARK: - The firmware's letters. Only the process "drive" takes them

enum { PostManager = 0, PostCrashes = 1, PostLog = 2, PostDebug = 3, PostReports = 4, PostSystemLog = 8 };
enum { ManagerHello = 1, ManagerHelloToo = 2, ManagerStart = 5, ManagerPower = 6, ManagerPowerIs = 7, ManagerPosts = 8, ManagerOwnPower = 11 };
enum { WantsMemory = 1, LogLine = 5, ReportsStart = 8, ReportsMore = 12 };
#define LETTER(kind)            ((uint64_t)(kind) << 52)
#define NEWEST_VERSION          12u
#define OLDEST_VERSION          11u
#define POWER_ON                0x20u
#define POWER_WAKES             0x220u
#define POWER_QUIET             0x10u
#define POWER_SLEEPS            0x01u

static uint32_t firmwarePower, ownPower;
static int areAllPostsSaid;

static void fail(const char *why) { if (!hasFailed) kernelPrint("Drive: %s\n", why); hasFailed = 1; }

static void sendLetter(uint32_t post, uint64_t letter) {
    if (!waitForDevice(LETTERS_OUT_STATE, LETTERS_FULL, 0)) { fail("its firmware takes no letters"); return; }
    writeWide(LETTERS_OUT, letter);
    writeWide(LETTERS_OUT + 8, post);
}

static uint32_t ownPlaces;              // of the gate
static int letThrough(PhysicalAddress address, uint32_t byteCount) {
    for (uint32_t place = 0; place < GATE_PLACES; place++) {
        if (readDevice(GATE + 4 * place) >> 24) continue;
        writeDevice(GATE + 0x40 + 4 * place, (uint32_t)(address >> 12));
        writeDevice(GATE + 4 * place, GATE_ALLOWS_ALL | byteCount >> 12);
        ownPlaces |= 1u << place;
        return 1;
    }
    return 0;
}

static void giveMemory(uint32_t post, uint64_t letter) {
    uint64_t pages = letter >> 44 & 0xFF;
    if (letter & 0x3FFFFFFFFFFull) return;          // it has some already
    uint32_t order = orderForBytes(pages << 12 < DEVICE_PAGE ? DEVICE_PAGE : (uint32_t)pages << 12);
    void *memory = allocatePages(order);
    if (!memory || !letThrough(physicalAddress(memory), PAGE_SIZE << order)) { fail("no memory for its firmware"); return; }
    sendLetter(post, LETTER(WantsMemory) | pages << 44 | physicalAddress(memory));
}

static void answerManager(uint64_t letter) {
    static uint32_t posts;
    uint32_t low = (uint32_t)letter;
    switch (letter >> 52 & 0xFF) {
    case ManagerHello: {
        uint32_t version = low >> 16 < NEWEST_VERSION ? low >> 16 : NEWEST_VERSION;
        if ((low & 0xFFFF) > NEWEST_VERSION || version < OLDEST_VERSION) { fail("its firmware speaks another version"); return; }
        sendLetter(PostManager, LETTER(ManagerHelloToo) | version << 16 | version);
        break;
    }
    case ManagerPosts: {
        static const uint8_t wanted[] = { PostDebug, PostCrashes, PostLog, PostReports, PostSystemLog };
        uint64_t isLast = letter >> 51 & 1, group = letter >> 32 & 7;
        if (group == 0) posts = low;
        sendLetter(PostManager, LETTER(ManagerPosts) | isLast << 51 | group << 32 | !isLast);
        if (!isLast) break;
        for (uint32_t index = 0; index < sizeof wanted; index++) if (posts >> wanted[index] & 1) sendLetter(PostManager, LETTER(ManagerStart) | (uint64_t)wanted[index] << 32 | 2);
        areAllPostsSaid = 1;
        break;
    }
    case ManagerPowerIs: firmwarePower = low & 0xFFFF; break;
    case ManagerOwnPower: ownPower = low & 0xFFFF; break;
    default: break;
    }
}

static void takeLetters(void) {
    static int hasCrashMemory;
    while (!hasFailed && !(readDevice(LETTERS_IN_STATE) & LETTERS_EMPTY)) {
        uint64_t letter = readWide(LETTERS_IN);
        uint32_t post = (uint32_t)readWide(LETTERS_IN + 8) & 0xFF, kind = letter >> 52 & 0xFF;
        if (post == PostManager) answerManager(letter);
        else if (post == PostCrashes && kind == WantsMemory) {
            if (hasCrashMemory) { fail("its firmware has stopped"); return; }
            hasCrashMemory = 1;
            giveMemory(post, letter);
        }
        else if ((post == PostLog || post == PostReports) && kind == WantsMemory) giveMemory(post, letter);
        else if ((post == PostLog && kind == LogLine) || (post == PostReports && (kind == ReportsStart || kind == ReportsMore))) sendLetter(post, letter);      // read
    }
}

// MARK: - Commands: one at a time, always with number 0. There is a queue for the drive's own affairs, and one for its blocks

#define QUEUE_LENGTH            64u
enum { OwnEndCommands = 0x00, OwnMakeCommands = 0x01, OwnEndAnswers = 0x04, OwnMakeAnswers = 0x05, OwnDescribe = 0x06, CommandFlush = 0x00, CommandWrite = 0x01, CommandRead = 0x02 };
enum { DescribeSpace = 0, DescribeDrive = 1 };
#define IN_ONE_PIECE            1u
#define WITH_INTERRUPT          2u
#define MEMORY_IS_WRITTEN       1u
#define MEMORY_IS_READ          2u
typedef struct { uint8_t kind, flags, number, unused; uint32_t space, unused2[2]; uint64_t unused3, memory, moreMemory; uint32_t words[6]; } Command;
typedef struct { uint64_t result; uint32_t unused; volatile uint16_t number, status; } Answer;
typedef struct { uint8_t kind, flags, number, unused; uint32_t length; uint64_t unused2[2], memory, moreMemory, unused3[11]; } Use;
_Static_assert(sizeof(Command) == 64 && sizeof(Answer) == 16 && sizeof(Use) == 128, "as the drive has them");

typedef struct { Command *commands; Answer *answers; Use *uses; PhysicalAddress start, answersRead; uint32_t next, turn; } Queue;
static Queue ownQueue = { .start = OWN_START, .answersRead = OWN_ANSWERS_READ, .turn = 1 }, queue = { .start = START, .answersRead = ANSWERS_READ, .turn = 1 };
static int isBusy, hasAnswer;
static uint32_t answerStatus;
static uint8_t *transfer;               // what is read comes here first, and what is written
static uint64_t *transferPages;         // where its pages are, from the second on

static void takeAnswer(Queue *from) {
    if (!from->answers) return;
    const Answer *answer = &from->answers[from->next];
    uint32_t status = answer->status;
    if ((status & 1) != from->turn) return;
    __asm__ volatile("dsb sy" ::: "memory");
    writeDevice(USE_IS_OVER, answer->number);
    if (readDevice(USE_STATE)) fail("it does not let go of memory");
    if (++from->next == QUEUE_LENGTH) { from->next = 0; from->turn ^= 1; }
    writeDevice(from->answersRead, from->next);
    answerStatus = status >> 1;
    hasAnswer = 1;
    wakeSleepers(&hasAnswer);
}
static void hearDrive(void) { takeAnswer(&ownQueue); takeAnswer(&queue); }

static int perform(Queue *in, const Command *command) {
    in->commands[0] = *command;
    in->uses[0] = (Use){ .flags = !command->memory ? 0 : in == &queue && command->kind == CommandWrite ? MEMORY_IS_READ : MEMORY_IS_WRITTEN, .length = command->words[2], .memory = command->memory, .moreMemory = command->moreMemory };
    hasAnswer = 0;
    writeDevice(in->start, 0);
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(PATIENCE_MILLISECONDS);
    while (!hasAnswer) {
        if (hasFailed) return -X51ErrorDevice;
        if (readTimeBase() > limit) { fail("a command was not answered"); return -X51ErrorDevice; }
        sleepOn(&hasAnswer, 0, readTimeBase() + ticksFromMilliseconds(20));
        if (!hasAnswer) takeAnswer(in);     // in case the interrupt did not come
    }
    if (!answerStatus) return 0;
    kernelPrint("Drive: command %x was answered with %x\n", (unsigned)command->kind, (unsigned)answerStatus);
    return -X51ErrorDevice;
}

static void beginTurn(void) { while (isBusy) sleepOn(&isBusy, 0, 0); isBusy = 1; }
static void leaveTurn(void) { isBusy = 0; wakeSleepers(&isBusy); }

// Up to longestTransfer blocks, into `transfer` or out of it.
static int movePortion(uint32_t firstBlock, uint32_t blockCount, uint8_t kind) {
    Command command = { .kind = kind, .space = 1, .memory = physicalAddress(transfer), .words = { firstBlock, 0, blockCount - 1 } };
    if (blockCount == 2) command.moreMemory = physicalAddress(transfer) + DRIVE_BLOCK;
    else if (blockCount > 2) command.moreMemory = physicalAddress(transferPages);
    return perform(&queue, &command);
}
static int moveBlocks(uint32_t firstBlock, uint32_t blockCount, uint8_t *place, uint8_t kind) {
    if (!isRunning) return -X51ErrorDevice;
    if (firstBlock > blockLimit || blockCount > blockLimit - firstBlock) return -X51ErrorInvalid;
    while (blockCount) {
        uint32_t portion = blockCount < longestTransfer ? blockCount : longestTransfer;
        beginTurn();
        if (kind == CommandWrite) memcpy(transfer, place, (size_t)portion * DRIVE_BLOCK);
        int status = isRunning ? movePortion(firstBlock, portion, kind) : -X51ErrorDevice;
        if (status == 0 && kind == CommandRead) memcpy(place, transfer, (size_t)portion * DRIVE_BLOCK);
        leaveTurn();
        if (status < 0) return status;
        firstBlock += portion;
        blockCount -= portion;
        place += (size_t)portion * DRIVE_BLOCK;
    }
    return 0;
}

uint32_t driveBlockCount(void) { return blockLimit; }
int readDrive(uint32_t firstBlock, uint32_t blockCount, void *memory) { return moveBlocks(firstBlock, blockCount, memory, CommandRead); }

static uint32_t writableStart, writableCount;
void letDriveBeWritten(uint32_t firstBlock, uint32_t blockCount) { writableStart = firstBlock; writableCount = blockCount; }
int writeDrive(uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    if (firstBlock < writableStart || firstBlock - writableStart > writableCount || blockCount > writableCount - (firstBlock - writableStart)) {
        kernelPrint("Drive: %u blocks at %u are not X51's: nothing is written\n", (unsigned)blockCount, (unsigned)firstBlock);
        return -X51ErrorNotPermitted;
    }
    return moveBlocks(firstBlock, blockCount, (uint8_t *)memory, CommandWrite);
}
int flushDrive(void) {
    const Command command = { .kind = CommandFlush, .space = 1 };
    beginTurn();
    int status = isRunning ? perform(&queue, &command) : -X51ErrorDevice;
    leaveTurn();
    return status;
}

// MARK: - Start and end

static int givePower(PhysicalAddress address) {
    writeDevice(address, (readDevice(address) & 0xEFFFFCF0u) | 0xF);
    return waitForDevice(address, 0xF0, 0xF0);
}

static int wakeFirmware(void) {
    if (!givePower(DRIVE_POWER) || !givePower(DRIVE_LINK_POWER)) { fail("no power"); return 0; }
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) | FIRMWARE_RUNS);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_WAKES);
    for (uint32_t waited = 0; firmwarePower != POWER_ON || !areAllPostsSaid; waited++) {
        takeLetters();
        if (waited == PATIENCE_MILLISECONDS) fail("its firmware does not start");
        if (hasFailed) return 0;
        sleepMilliseconds(1);
    }
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_ON);
    for (uint32_t waited = 0; readDevice(FIRMWARE_STATE) != FIRMWARE_IS_READY; waited++) {
        takeLetters();
        if (waited == PATIENCE_MILLISECONDS) fail("its firmware is not ready");
        if (hasFailed) return 0;
        sleepMilliseconds(1);
    }
    return 1;
}

static int makeQueue(Queue *made) {
    made->commands = allocatePages(DEVICE_PAGE_ORDER);
    made->answers = allocatePages(DEVICE_PAGE_ORDER);
    made->uses = allocatePages(DEVICE_PAGE_ORDER);
    return made->commands && made->answers && made->uses;
}

static int openQueues(void) {
    transfer = allocatePages(TRANSFER_ORDER);
    transferPages = allocatePage();
    if (!makeQueue(&ownQueue) || !makeQueue(&queue) || !transfer || !transferPages) { fail("no memory"); return 0; }
    for (uint32_t index = 1; index < LONGEST_TRANSFER; index++) transferPages[index - 1] = physicalAddress(transfer) + index * DRIVE_BLOCK;
    const uint32_t lengths = (QUEUE_LENGTH - 1) << 16 | (QUEUE_LENGTH - 1);
    writeDevice(START_BY_NUMBER, readDevice(START_BY_NUMBER) | 1);
    writeDevice(MOST_AT_ONCE, lengths);
    writeDevice(USES_COUNT, QUEUE_LENGTH - 1);
    writeHalves(OWN_USES, physicalAddress(ownQueue.uses));
    writeHalves(USES, physicalAddress(queue.uses));
    writeDevice(DRIVE_CONTROL, readDevice(DRIVE_CONTROL) & ~CONTROL_ON);
    if (!waitForDevice(DRIVE_STATE, STATE_READY, 0)) { fail("it does not stop"); return 0; }
    writeHalves(OWN_COMMANDS, physicalAddress(ownQueue.commands));
    writeHalves(OWN_ANSWERS, physicalAddress(ownQueue.answers));
    writeDevice(OWN_LENGTHS, lengths);
    writeDevice(DRIVE_CONTROL, (readDevice(DRIVE_CONTROL) & ~CONTROL_END_BITS) | CONTROL_ON);
    if (!waitForDevice(DRIVE_STATE, STATE_READY, STATE_READY)) { fail("it does not start"); return 0; }
    handleInterrupt(DRIVE_INTERRUPT, hearDrive);
    const Command makeAnswers = { .kind = OwnMakeAnswers, .memory = physicalAddress(queue.answers), .words = { (QUEUE_LENGTH - 1) << 16 | 1, IN_ONE_PIECE | WITH_INTERRUPT } };
    const Command makeCommands = { .kind = OwnMakeCommands, .memory = physicalAddress(queue.commands), .words = { (QUEUE_LENGTH - 1) << 16 | 1, 1u << 16 | IN_ONE_PIECE } };
    return perform(&ownQueue, &makeAnswers) == 0 && perform(&ownQueue, &makeCommands) == 0;
}

static int describe(uint32_t space, uint32_t what) {
    const Command command = { .kind = OwnDescribe, .space = space, .memory = physicalAddress(transfer), .words = { what } };
    return perform(&ownQueue, &command) == 0;
}

static int readSize(char name[41]) {
    if (!describe(0, DescribeDrive)) return 0;
    memcpy(name, transfer + 24, 40);
    uint32_t length = 40;
    while (length && (name[length - 1] == ' ' || !name[length - 1])) length--;
    name[length] = 0;
    uint32_t most = transfer[77];       // it takes 2^that pages at once; 0: any number
    if (most && most < 32 && 1u << most < longestTransfer) longestTransfer = 1u << most;
    if (!describe(1, DescribeSpace)) return 0;
    uint64_t blocks;
    memcpy(&blocks, transfer, sizeof blocks);
    uint32_t sizeOrder = transfer[128 + 4 * (transfer[26] & 15) + 2];
    if (sizeOrder != 12 || !blocks || blocks > 0xFFFFFFFF) { fail("its blocks are not 4 KB"); return 0; }
    blockLimit = (uint32_t)blocks;
    return 1;
}

// Before the Mac restarts, or another kernel begins: the drive ends in order, and can be started again from nothing.
void stopDrive(void) {
    if (!isRunning) return;
    beginTurn();                        // and never gives it back
    isRunning = 0;
    const Command endCommands = { .kind = OwnEndCommands, .words = { 1 } }, endAnswers = { .kind = OwnEndAnswers, .words = { 1 } };
    if (perform(&ownQueue, &endCommands) == 0) perform(&ownQueue, &endAnswers);
    writeDevice(DRIVE_CONTROL, (readDevice(DRIVE_CONTROL) & ~CONTROL_END_BITS) | CONTROL_ENDS);
    if (!waitForDevice(DRIVE_STATE, STATE_END_BITS, STATE_ENDED)) { fail("it does not end"); return; }
    writeDevice(DRIVE_CONTROL, readDevice(DRIVE_CONTROL) & ~CONTROL_ON);
    waitForDevice(DRIVE_STATE, STATE_READY, 0);
    sendLetter(PostManager, LETTER(ManagerOwnPower) | POWER_QUIET);
    for (uint32_t waited = 0; ownPower != POWER_QUIET && waited < 1000 && !hasFailed; waited++) sleepMilliseconds(1);
    sendLetter(PostManager, LETTER(ManagerPower) | POWER_SLEEPS);
    for (uint32_t waited = 0; firmwarePower != POWER_SLEEPS && waited < 1000 && !hasFailed; waited++) sleepMilliseconds(1);
    kernelPrint(firmwarePower == POWER_SLEEPS ? "Drive: ended\n" : "Drive: its firmware does not go to sleep\n");
    hasFailed = 1;                      // the process "drive" ends, and reads no more letters
    sleepMilliseconds(30);
    writeDevice(FIRMWARE_CONTROL, readDevice(FIRMWARE_CONTROL) & ~FIRMWARE_RUNS);
    uint32_t power = readDevice(DRIVE_POWER);
    writeDevice(DRIVE_POWER, power | POWER_IS_KEPT_OFF);
    writeDevice(DRIVE_POWER, power | POWER_IS_KEPT_OFF | POWER_RESETS);
    sleepMilliseconds(1);
    writeDevice(DRIVE_POWER, power | POWER_IS_KEPT_OFF);
    writeDevice(DRIVE_POWER, power & ~POWER_IS_KEPT_OFF);
    for (uint32_t place = 0; place < GATE_PLACES; place++) {
        if (!(ownPlaces >> place & 1)) continue;
        writeDevice(GATE + 4 * place, 0);
        writeDevice(GATE + 0x40 + 4 * place, 0);
    }
}

// MARK: - /dev/drive: whole blocks, from the first on. Writing a number to it says which is read next,
// and "room for X51" gives X51 the largest part without a partition

static int readDevice4K(void *context, DeviceRequest *request) {
    (void)context;
    uint32_t block = *request->position, count = request->byteCount / DRIVE_BLOCK;
    if (!count) return -X51ErrorInvalid;
    if (block >= blockLimit) return 0;
    if (count > blockLimit - block) count = blockLimit - block;
    if (count > 1024) count = 1024;
    int status = readDrive(block, count, request->bytes);
    if (status < 0) return status;
    *request->position += count;
    return (int)(count * DRIVE_BLOCK);
}
static int chooseBlock(void *context, DeviceRequest *request) {
    static const char takes[] = "room for X51";
    (void)context;
    uint64_t block = 0;
    uint32_t length = request->byteCount;
    if (length && request->bytes[length - 1] == '\n') length--;
    if (length == sizeof takes - 1 && memcmp(request->bytes, takes, length) == 0) { int status = takeRoom(); return status < 0 ? status : (int)request->byteCount; }
    if (!length || length > 10) return -X51ErrorInvalid;
    for (uint32_t index = 0; index < length; index++) {
        if (request->bytes[index] < '0' || request->bytes[index] > '9') return -X51ErrorInvalid;
        block = block * 10 + request->bytes[index] - '0';
    }
    if (block >= blockLimit) return -X51ErrorInvalid;
    *request->position = (uint32_t)block;
    return (int)request->byteCount;
}

static void runDrive(void) {
    static const DeviceCalls calls = { .read = readDevice4K, .write = chooseBlock };
    uint32_t started = uptimeMilliseconds();
    char name[41];
    if (wakeFirmware() && openQueues() && readSize(name)) {
        isRunning = 1;
        kernelPrint("Drive: %s, %u MB, %u KB at once, after %u ms\n", name, (unsigned)(blockLimit / 256), (unsigned)(longestTransfer * 4), (unsigned)(uptimeMilliseconds() - started));
        while (!volumeIsMounted()) { takeLetters(); sleepMilliseconds(10); }
        int status = publishOwnDevice("drive", 0600, &calls, NULL);
        if (status < 0) kernelPrint("Drive: no /dev/drive: error %d\n", -status);
    }
    while (!hasFailed) { takeLetters(); sleepMilliseconds(10); }
    isRunning = 0;
    endKernelProcess();
}

void startDrive(void) { startKernelProcess("drive", runDrive); }
int driveIsReady(void) {
    for (uint32_t waited = 0; !isRunning && !hasFailed && waited < 2 * PATIENCE_MILLISECONDS; waited++) sleepMilliseconds(1);
    return isRunning;
}
