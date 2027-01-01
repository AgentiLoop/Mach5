// X51's room on a Mac's drive (X51/Kernel/AppleSilicon/Volume.c), with a pretend drive of the mini's size and partitions:
//   volume.sh, which makes two images for it. Every start is a process of its own; the drive is a file with holes.
// The power goes at any write or flush: what was written after the last flush may then be there or not.
#include "../../X51/Kernel/AppleSilicon/Volume.c"
#include <fcntl.h>
#include <stdarg.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#define BLOCKS 61279344u
#define FREE_FIRST 30658822u
#define FREE_LAST 59968629u
uint64_t volumeAddress, startFlags;
// Another kernel begins: that ends the process, with which one it is, and 10 more for a trial.
void startOtherKernel(uint8_t *image, uint32_t byteCount, int isTrial) { _exit(byteCount == 0x4004 ? 40 + image[64] + 10 * isTrial : 99); }
__typeof__(bootArguments) bootArguments;
static uint8_t *drive;
static uint32_t allowedFirst, allowedCount, writesLeft = ~0u, seed = 1, outside, clockSeconds, wasSaid;
static struct { uint32_t block; uint8_t before[4096]; } *open_;      // written since the last flush
static uint32_t openCount;
#define OPEN_LIMIT 400000u

void kernelPrint(const char *format, ...) { va_list list; va_start(list, format); wasSaid++; if (getenv("SAY")) vprintf(format, list); va_end(list); }
uint32_t uptimeMilliseconds(void) { return 0; }
uint32_t wallClockSeconds(void) { return clockSeconds; }
void noteTime(uint32_t seconds) { if (seconds > clockSeconds) clockSeconds = seconds; }
int driveIsReady(void) { return 1; }
uint32_t driveBlockCount(void) { return BLOCKS; }
static uint32_t nextRandom(void) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return seed; }
static void step(void) {
    if (writesLeft-- ) return;
    for (uint32_t index = openCount; index--;) if (nextRandom() & 1) memcpy(drive + (size_t)open_[index].block * 4096, open_[index].before, 4096);
    _exit(77);
}
int readDrive(uint32_t first, uint32_t count, void *memory) { if (first > BLOCKS || count > BLOCKS - first) return -X51ErrorInvalid; memcpy(memory, drive + (size_t)first * 4096, (size_t)count * 4096); return 0; }
void letDriveBeWritten(uint32_t first, uint32_t count) { allowedFirst = first; allowedCount = count; if (first < FREE_FIRST || first + count - 1 > FREE_LAST) outside++; }
int writeDrive(uint32_t first, uint32_t count, const void *memory) {
    if (first < allowedFirst || first - allowedFirst > allowedCount || count > allowedCount - (first - allowedFirst)) { outside++; return -X51ErrorNotPermitted; }
    for (uint32_t index = 0; index < count; index++) {
        step();
        if (writesLeft < 0x80000000u && openCount < OPEN_LIMIT) { open_[openCount].block = first + index; memcpy(open_[openCount++].before, drive + (size_t)(first + index) * 4096, 4096); }
        memcpy(drive + (size_t)(first + index) * 4096, (const uint8_t *)memory + (size_t)index * 4096, 4096);
    }
    return 0;
}
int flushDrive(void) { step(); openCount = 0; return 0; }

static uint32_t timeNow(void *c) { (void)c; return clockSeconds; }
static int readIt(void *c, uint32_t f, uint32_t n, void *m) { (void)c; return readBlocks(f, n, m); }
static int writeIt(void *c, uint32_t f, uint32_t n, const void *m) { (void)c; return writeBlocks(f, n, m); }
static int flushIt(void *c) { (void)c; return flushBlocks(); }
static void *get(void *c, size_t n) { (void)c; return calloc(1, n); }
static void give(void *c, void *m, size_t n) { (void)c; (void)n; free(m); }
StrataDevice storageDevice = { NULL, 0, readIt, writeIt, flushIt, timeNow, get, give };

static int failures;
#define CHECK(what) do { if (!(what)) { printf("WRONG line %d: %s\n", __LINE__, #what); failures++; } } while (0)

// MARK: - The drive's list

static void put32(uint32_t place, uint32_t v) { memcpy(drive + 4096 + place, &v, 4); }
static void put64(uint32_t place, uint64_t v) { memcpy(drive + 4096 + place, &v, 8); }
static void sealList(void) {
    put32(88, sumOf(drive + 8192, 128 * 128));
    put32(16, 0);
    put32(16, sumOf(drive + 4096, 92));
}
static void setPartition(uint32_t index, uint64_t first, uint64_t last) { Partition *p = (Partition *)(void *)(drive + 8192 + index * 128); memset(p->kind, first ? 7 : 0, 16); p->first = first; p->last = last; }
static void makeList(void) {
    memcpy(drive + 4096, "EFI PART", 8);
    put32(8, 0x10000); put32(12, 92); put64(24, 1); put64(32, BLOCKS - 1); put64(40, 6); put64(48, 61279338);
    memset(drive + 4096 + 56, 0x5A, 16);
    put64(72, 2); put32(80, 128); put32(84, 128);
    setPartition(0, 6, 128005); setPartition(1, 128006, 30048517); setPartition(2, 30048518, 30658821); setPartition(3, 59968630, 61279338);
    sealList();
}

// MARK: - Starts

static void *imageMemory(const char *path) {
    if (!path) {                                            // a kernel without a volume behind it
        static uint64_t nothing[VOLUME_ALIGNMENT / 8];
        volumeAddress = (uint64_t)(uintptr_t)nothing; bootArguments.endOfData = volumeAddress;
        return nothing;
    }
    int file = open(path, O_RDONLY); struct stat s; fstat(file, &s);
    uint8_t *memory = mmap(NULL, (size_t)s.st_size + VOLUME_ALIGNMENT, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (file < 0 || read(file, memory + VOLUME_ALIGNMENT, (size_t)s.st_size) != s.st_size) { perror(path); exit(1); }
    close(file);
    ((uint64_t *)(void *)memory)[0] = VOLUME_MARK; ((uint64_t *)(void *)memory)[1] = (uint64_t)s.st_size;
    volumeAddress = (uint64_t)(uintptr_t)memory; bootArguments.endOfData = volumeAddress + VOLUME_ALIGNMENT + (uint64_t)s.st_size;
    return memory;
}
static StrataVolume *volume;
static int readText(const char *directory, const char *name, char *text) {
    uint32_t node; memset(text, 0, 200);
    int status = strataLookup(volume, 0, STRATA_ROOT_NODE, directory, (uint32_t)strlen(directory), &node);
    if (status == 0) status = strataLookup(volume, 0, node, name, (uint32_t)strlen(name), &node);
    return status < 0 ? status : strataRead(volume, 0, node, 0, text, 199);
}
static int rename_(const char *from, const char *to) { uint32_t freed; return strataRename(volume, STRATA_ROOT_NODE, from, (uint32_t)strlen(from), STRATA_ROOT_NODE, to, (uint32_t)strlen(to), &freed); }
static void change(const char *from, const char *to, int isTried) {      // as ./update.sh and Files.c do
    imageMemory(NULL);
    CHECK(prepareStorage() == 0 && strataMount(&storageDevice, 4096, &volume) == 0);
    if (from) CHECK(rename_(from, to) == 0);
    CHECK(strataUnmount(volume) == 0);
    if (isTried) CHECK(prepareTrial() == 0);
}
static void spoil(void) {
    uint32_t node;
    imageMemory(NULL);
    CHECK(prepareStorage() == 0 && strataMount(&storageDevice, 4096, &volume) == 0);
    CHECK(strataLookup(volume, 0, STRATA_ROOT_NODE, "System", 6, &node) == 0 && strataLookup(volume, 0, node, "Kernel.m1", 9, &node) == 0);
    CHECK(strataWrite(volume, node, 5000, "x", 1) == 1 && strataUnmount(volume) == 0);
}
static void starter(void) { startFlags = START_IS_STARTER; imageMemory(NULL); CHECK(prepareStorage() == 0 && driveStart); }
// What a start is to find. where: 1 on the drive, 0 in memory. version: of the system. note: what /Home/note has; "" none.
static void begin(const char *image, int where, const char *version, const char *note, const char *newNote) {
    imageMemory(image);
    CHECK(prepareStorage() == 0);
    CHECK((driveStart != 0) == where);
    CHECK(strataMount(&storageDevice, 4096, &volume) == 0);
    char text[200]; uint32_t node, directory;
    CHECK(readText("System", "version", text) > 0 && strcmp(text, version) == 0);
    CHECK(readText("Apps", "app", text) > 0 && strcmp(text, version) == 0);
    if (*note) CHECK(readText("Home", "note", text) > 0 && strcmp(text, note) == 0); else CHECK(readText("Home", "note", text) == -X51ErrorNotFound);
    CHECK(strataLookup(volume, 0, STRATA_ROOT_NODE, "dev", 3, &node) == 0);
    CHECK(strataLookup(volume, 0, STRATA_ROOT_NODE, NEW_NAME, 7, &node) == -X51ErrorNotFound);
    CHECK(strataLookup(volume, 0, STRATA_ROOT_NODE, OLD_NAME, 7, &node) == -X51ErrorNotFound);
    StrataNodeInformation a;
    CHECK(strataLookup(volume, 0, STRATA_ROOT_NODE, "Home", 4, &directory) == 0 && strataNodeInformation(volume, 0, directory, &a) == 0 && a.owner == 100);
    if (*newNote) {
        CHECK(strataCreate(volume, directory, "note", 4, STRATA_KIND_FILE | 0644, 100, 0, 0, &node) == 0);
        CHECK(strataWrite(volume, node, 0, newNote, (uint32_t)strlen(newNote)) == (int)strlen(newNote));
    }
    StrataVerification v;
    CHECK(strataVerify(volume, &v) == 0 && !v.damagedBlocks && !v.wrongLinkCounts && !v.badDirectoryEntries);
    CHECK(strataUnmount(volume) == 0);
}
#define START(...) do { fflush(stdout); int child = fork(), how; if (!child) { __VA_ARGS__; CHECK(!outside); fflush(stdout); _exit(failures != 0); } waitpid(child, &how, 0); result = WIFEXITED(how) ? WEXITSTATUS(how) : 99; } while (0)
#define WHOLE(...) do { START(__VA_ARGS__); CHECK(result == 0); } while (0)

static uint32_t apple(void) { // that nothing but X51's own room has changed
    uint32_t sum = sumOf(drive, 256 * 4096);
    sum ^= sumOf(drive + (size_t)(FREE_FIRST - 256) * 4096, 256 * 4096) * 3;
    return sum ^ sumOf(drive + (size_t)(FREE_LAST + 1) * 4096, 256 * 4096) * 5;
}

int main(int count, char **arguments) {
    const char *one = arguments[1], *two = arguments[2], *path = arguments[3];
    int result, file = open(path, O_RDWR | O_CREAT | O_TRUNC, 0600);
    if (count < 4 || file < 0 || ftruncate(file, (off_t)BLOCKS * 4096)) { perror("drive"); return 1; }
    drive = mmap(NULL, (size_t)BLOCKS * 4096, PROT_READ | PROT_WRITE, MAP_SHARED, file, 0);
    open_ = mmap(NULL, sizeof *open_ * OPEN_LIMIT, PROT_READ | PROT_WRITE, MAP_ANON | MAP_PRIVATE, -1, 0);
    if (drive == MAP_FAILED) { perror("mmap"); return 1; }
    makeList();
    for (uint32_t b = 0; b < 256; b++) { memset(drive + (size_t)(FREE_FIRST - 256 + b) * 4096, 0xC3, 4096); memset(drive + (size_t)(FREE_LAST + 1 + b) * 4096, 0xD4, 4096); }
    uint32_t before = apple();

    WHOLE(begin(one, 0, "1", "", ""));                      // nobody gave it room: in memory, nothing on the drive
    CHECK(apple() == before && drive[(size_t)30658816 * 4096 + 256 * 4096] == 0);
    WHOLE(imageMemory(NULL); CHECK(prepareStorage() == -X51ErrorNotFound));
    drive[(size_t)(30659072 + 9) * 4096] = 1;               // something is there
    WHOLE(CHECK(takeRoom() == -X51ErrorBusy));
    drive[(size_t)(30659072 + 9) * 4096] = 0;
    WHOLE(CHECK(takeRoom() == 0); CHECK(room.first == 30659072 && room.first + room.count == 59968512); CHECK(takeRoom() == -X51ErrorExists));
    WHOLE(imageMemory(NULL); CHECK(prepareStorage() == -X51ErrorNotFound));     // room, but no volume in it
    WHOLE(begin(one, 1, "1", "", "kept"));
    WHOLE(begin(NULL, 1, "1", "kept", ""));                // the kernel alone uses what is there
    WHOLE(begin(one, 1, "1", "kept", ""));
    WHOLE(begin(two, 1, "2", "kept", ""));                  // another system, the same /Home
    WHOLE(begin(one, 1, "1", "kept", ""));

    // The kernel iBoot starts goes over to the one on the drive.
    #define STARTS(wanted) do { START(starter()); CHECK(result == (wanted)); } while (0)
    STARTS(41);
    WHOLE(change(NULL, NULL, 1));                           // a trial with nothing to try is a usual start, and only once
    STARTS(41); STARTS(41);
    WHOLE(begin(two, 1, "2", "kept", ""));
    STARTS(42);
    WHOLE(change("System", "System.next", 1));
    STARTS(52);                                             // the trial
    STARTS(0);                                              // once; and there is no other, so this kernel does
    WHOLE(change("System.next", "System.before", 0));       // nobody kept it: the one before
    STARTS(42);
    WHOLE(change("System.before", "System", 0));
    STARTS(42);
    WHOLE(spoil()); STARTS(0);                              // a damaged one is not started
    WHOLE(begin(one, 1, "1", "kept", ""));
    STARTS(41);

    drive[4096 + 60] ^= 1;                                  // a list with a wrong sum
    WHOLE(begin(one, 0, "1", "", ""));
    CHECK(({ int s; START(s = takeRoom(); CHECK(s == -X51ErrorDamaged)); result == 0; }));
    drive[4096 + 60] ^= 1;
    setPartition(4, 40000000, 40000100); sealList();        // somebody made a partition in it
    WHOLE(begin(one, 0, "1", "", ""));
    setPartition(4, 0, 0);
    setPartition(1, 128006, 31000000); sealList();          // the one before it grew into it (and over another)
    WHOLE(begin(one, 0, "1", "", ""));
    setPartition(1, 128006, 30048517);
    setPartition(3, 59968400, 61279338); sealList();        // the one behind it
    WHOLE(begin(one, 0, "1", "", ""));
    makeList();
    drive[(size_t)30659072 * 4096 + 3] ^= 1;                // one of the two marks is broken
    WHOLE(begin(one, 1, "1", "kept", ""));
    drive[(size_t)30659072 * 4096 + 3] ^= 1;
    CHECK(apple() == before);

    // The power goes while the system is replaced, and later at another place again.
    uint32_t cuts = count > 4 ? (uint32_t)atoi(arguments[4]) : 60, cutCount = 0;
    const char *has = "1";
    for (uint32_t turn = 0; turn < cuts; turn++) {
        const char *next = has[0] == '1' ? "2" : "1", *image = has[0] == '1' ? two : one;
        uint32_t at = (nextRandom() % 3 ? nextRandom() % 3000 : nextRandom() % 200) + 1, own = nextRandom() | 1;
        START(seed = own; writesLeft = at; imageMemory(image); prepareStorage(); writesLeft = ~0u);
        if (result == 77) cutCount++; else CHECK(result == 0);
        if (turn % 2) { WHOLE(begin(image, 1, next, "kept", "")); has = next; }
        else WHOLE(begin(has[0] == '1' ? one : two, 1, has, "kept", ""));     // the older image again
    }
    // And while the first volume is made.
    for (uint32_t turn = 0; turn < cuts / 4; turn++) {
        memset(drive + (size_t)30659072 * 4096, 0, 256 * 4096);
        WHOLE(CHECK(takeRoom() == 0));
        uint32_t at = nextRandom() % 3000 + 1;
        START(writesLeft = at; imageMemory(one); prepareStorage(); writesLeft = ~0u);
        if (result == 77) cutCount++;
        WHOLE(begin(one, 1, "1", "", ""));
    }
    CHECK(apple() == before);
    printf("%s: %d wrong; the power went %u times\n", failures ? "NOT RIGHT" : "all right", failures, cutCount);
    unlink(path);
    return failures != 0;
}
