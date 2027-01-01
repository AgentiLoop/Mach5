// The volume: on the Mac's own drive, or in memory.
//
// Behind the kernel's image is a volume with the system that belongs to it. On the drive X51 has only what somebody gave it
// ("room for X51" written to /dev/drive): the largest part that no partition has. There, at its start, is X51's mark, which
// says how far it goes. Every start holds that against the drive's list of partitions, and X51 writes nowhere else. If the
// mark is there, the volume behind it is X51's: made at the first start, and given each new image's system, while /Home and all
// else stays. Without it, or if anything is wrong, the image's volume in memory is used, and nothing written to it stays.
// A kernel that came without a volume takes the one on the drive as it is. The one iBoot starts by itself (./m1boot.sh) only
// looks there for /System/Kernel.m1, and that one is the kernel from then on: so an update replaces it with the system.
#include "Peripherals.h"

// MARK: - In memory

#define VOLUME_BYTES            (1u << 30)      // it grows to that: an image is only as large as what is in it
static uint8_t *imageBytes, *memoryBytes;
static uint32_t imageBlocks, driveStart;        // driveStart: where the volume is on the drive; 0: it is in memory

static int isWithin(uint32_t firstBlock, uint32_t blockCount, uint32_t all) { return firstBlock <= all && blockCount <= all - firstBlock; }
int readBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory) {
    if (!isWithin(firstBlock, blockCount, storageDevice.blockCount)) return -X51ErrorInvalid;
    if (driveStart) return readDrive(driveStart + firstBlock, blockCount, memory);
    memcpy(memory, memoryBytes + (size_t)firstBlock * STRATA_BLOCK_SIZE, (size_t)blockCount * STRATA_BLOCK_SIZE);
    return 0;
}
int writeBlocks(uint32_t firstBlock, uint32_t blockCount, const void *memory) {
    if (!isWithin(firstBlock, blockCount, storageDevice.blockCount)) return -X51ErrorInvalid;
    if (driveStart) return writeDrive(driveStart + firstBlock, blockCount, memory);
    memcpy(memoryBytes + (size_t)firstBlock * STRATA_BLOCK_SIZE, memory, (size_t)blockCount * STRATA_BLOCK_SIZE);
    return 0;
}
int flushBlocks(void) { return driveStart ? flushDrive() : 0; }

static void useMemory(void) {
    uint64_t byteCount = (uint64_t)imageBlocks * STRATA_BLOCK_SIZE;
    driveStart = 0;
    memoryBytes = byteCount < VOLUME_BYTES ? allocateProgramPageRow(VOLUME_BYTES / PAGE_SIZE) : NULL;
    if (memoryBytes) {
        memcpy(memoryBytes, imageBytes, byteCount);
        byteCount = VOLUME_BYTES;       // strataMount takes the rest
    } else memoryBytes = imageBytes;
    storageDevice.blockCount = (uint32_t)(byteCount / STRATA_BLOCK_SIZE);
    kernelPrint("The volume is in memory, %u MB: nothing written to it stays.\n", (unsigned)(byteCount >> 20));
}

// MARK: - X51's room on the drive

#define ROOM_ALIGNMENT          256u            // blocks; so many are also before the volume, for the mark
#define LEAST_ROOM              (1u << 20)      // 4 GB
#define MOST_VOLUME_BLOCKS      ((1u << 27) - 32)       // the map of the free ones must be one piece of memory
#define MOST_LIST_BLOCKS        16u
#define ROOM_MARK               "X51's room here"
#define BUILD_BYTES             40u
typedef struct {
    char mark[16];
    uint32_t firstBlock, blockCount;            // of all of it, with the mark
    uint8_t drive[16];                          // which one, as its list of partitions says
    char build[BUILD_BYTES];                    // of the system on the volume; empty: there is no volume yet
    uint32_t sum;                               // of all before it
} Mark;
_Static_assert(sizeof(Mark) == 84, "as it is on the drive");
typedef struct { uint8_t kind[16], own[16]; uint64_t first, last; } Partition;
typedef struct { uint32_t first, count; } Room;

static uint32_t sumOf(const void *memory, uint32_t byteCount) {     // CRC-32
    const uint8_t *bytes = memory;
    uint32_t sum = ~0u;
    while (byteCount--) { sum ^= *bytes++; for (int bit = 0; bit < 8; bit++) sum = sum >> 1 ^ (sum & 1 ? 0xEDB88320u : 0); }
    return ~sum;
}

static uint8_t *list;                           // its head, and then the partitions, from the drive's block 1 on
static uint32_t partitionCount, partitionBytes;
static uint64_t firstUsable, lastUsable;
static const Partition *partitionAt(uint32_t index) {
    static const uint8_t none[16];
    const Partition *partition = (const Partition *)(const void *)(list + STRATA_BLOCK_SIZE + index * partitionBytes);
    return memcmp(partition->kind, none, sizeof none) ? partition : NULL;
}
static uint32_t wordAt(uint32_t place) { uint32_t word; memcpy(&word, list + place, sizeof word); return word; }
static uint64_t wideAt(uint32_t place) { uint64_t wide; memcpy(&wide, list + place, sizeof wide); return wide; }

static int readList(void) {
    if (!list && !(list = kernelAllocate((1 + MOST_LIST_BLOCKS) * STRATA_BLOCK_SIZE))) return -X51ErrorOutOfMemory;
    int status = readDrive(1, 1, list);
    if (status < 0) return status;
    uint32_t headBytes = wordAt(12), sum = wordAt(16);
    memset(list + 16, 0, 4);
    if (memcmp(list, "EFI PART", 8) != 0 || headBytes < 92 || headBytes > STRATA_BLOCK_SIZE || sumOf(list, headBytes) != sum || wideAt(24) != 1) return -X51ErrorDamaged;
    uint64_t place = wideAt(72);
    firstUsable = wideAt(40); lastUsable = wideAt(48);
    partitionCount = wordAt(80); partitionBytes = wordAt(84);
    if (partitionBytes < 128 || partitionBytes > STRATA_BLOCK_SIZE || partitionBytes % 128 || !partitionCount || partitionCount > MOST_LIST_BLOCKS * STRATA_BLOCK_SIZE / partitionBytes) return -X51ErrorDamaged;
    if (place < 2 || place > firstUsable || lastUsable >= driveBlockCount() || firstUsable > lastUsable) return -X51ErrorDamaged;
    status = readDrive((uint32_t)place, (partitionCount * partitionBytes + STRATA_BLOCK_SIZE - 1) / STRATA_BLOCK_SIZE, list + STRATA_BLOCK_SIZE);
    if (status < 0) return status;
    if (sumOf(list + STRATA_BLOCK_SIZE, partitionCount * partitionBytes) != wordAt(88)) return -X51ErrorDamaged;
    for (uint32_t index = 0; index < partitionCount; index++) {
        const Partition *partition = partitionAt(index);
        if (partition && (partition->first > partition->last || partition->last > lastUsable)) return -X51ErrorDamaged;
    }
    return 0;
}

// What no partition has from this block on: none, if one has it.
static Room roomFrom(uint64_t first) {
    uint64_t end = lastUsable + 1;
    first = (first + ROOM_ALIGNMENT - 1) & ~(uint64_t)(ROOM_ALIGNMENT - 1);
    for (uint32_t index = 0; index < partitionCount; index++) {
        const Partition *partition = partitionAt(index);
        if (!partition || partition->last < first) continue;
        if (partition->first <= first) return (Room){ 0, 0 };
        if (partition->first < end) end = partition->first;
    }
    end &= ~(uint64_t)(ROOM_ALIGNMENT - 1);
    return first + LEAST_ROOM <= end ? (Room){ (uint32_t)first, (uint32_t)(end - first) } : (Room){ 0, 0 };
}
static Room roomAfter(uint32_t index) {         // behind that partition, or before all of them
    if (index == partitionCount) return roomFrom(firstUsable);
    const Partition *partition = partitionAt(index);
    return partition ? roomFrom(partition->last + 1) : (Room){ 0, 0 };
}

// The mark is there twice, so that one is right if the power goes while the other is written.
static Room room;
static Mark mark;
static int readMark(Room there) {
    uint8_t *block = kernelAllocate(STRATA_BLOCK_SIZE);
    int isRight = 0;
    for (uint32_t copy = 0; block && copy < 2 && !isRight; copy++) {
        if (readDrive(there.first + copy, 1, block) < 0) continue;
        memcpy(&mark, block, sizeof mark);
        isRight = memcmp(mark.mark, ROOM_MARK, sizeof mark.mark) == 0 && mark.sum == sumOf(&mark, sizeof mark - sizeof mark.sum) && memcmp(mark.drive, list + 56, sizeof mark.drive) == 0
            && mark.firstBlock == there.first && mark.blockCount >= LEAST_ROOM && mark.blockCount <= there.count;
    }
    if (block) kernelRelease(block, STRATA_BLOCK_SIZE);
    if (isRight) room = (Room){ mark.firstBlock, mark.blockCount };
    return isRight;
}
static int writeMark(void) {
    uint8_t *block = kernelAllocate(STRATA_BLOCK_SIZE);
    if (!block) return -X51ErrorOutOfMemory;
    int status = 0;
    mark.sum = sumOf(&mark, sizeof mark - sizeof mark.sum);
    memcpy(block, &mark, sizeof mark);
    for (uint32_t copy = 0; copy < 2 && status == 0; copy++) {
        status = writeDrive(room.first + copy, 1, block);
        if (status == 0) status = flushDrive();
    }
    kernelRelease(block, STRATA_BLOCK_SIZE);
    return status;
}

static int findRoom(void) {
    for (uint32_t index = 0; index <= partitionCount; index++) {
        Room there = roomAfter(index);
        if (there.count && readMark(there)) return 1;
    }
    return 0;
}

// Somebody gives X51 the largest part of the drive that no partition has. It is used from the next start on.
int takeRoom(void) {
    Room largest = { 0, 0 };
    int status = readList();
    if (status < 0) return status;
    if (findRoom()) return -X51ErrorExists;
    for (uint32_t index = 0; index <= partitionCount; index++) { Room there = roomAfter(index); if (there.count > largest.count) largest = there; }
    if (!largest.count) return -X51ErrorNoSpace;
    uint64_t *blocks = kernelAllocate(ROOM_ALIGNMENT * STRATA_BLOCK_SIZE), any = 0;
    if (!blocks) return -X51ErrorOutOfMemory;
    status = readDrive(largest.first, ROOM_ALIGNMENT, blocks);
    for (uint32_t index = 0; index < ROOM_ALIGNMENT * STRATA_BLOCK_SIZE / sizeof *blocks; index++) any |= blocks[index];
    kernelRelease(blocks, ROOM_ALIGNMENT * STRATA_BLOCK_SIZE);
    if (status < 0) return status;
    if (any) return -X51ErrorBusy;              // something is there, though no partition is
    room = largest;
    memset(&mark, 0, sizeof mark);
    memcpy(mark.mark, ROOM_MARK, sizeof mark.mark);
    mark.firstBlock = room.first;
    mark.blockCount = room.count;
    memcpy(mark.drive, list + 56, sizeof mark.drive);
    letDriveBeWritten(room.first, room.count);
    status = writeMark();
    if (status == 0) kernelPrint("Drive: %u MB from block %u on are X51's from the next start on\n", (unsigned)(room.count / 256), (unsigned)room.first);
    return status;
}

// MARK: - The system of the image, for the volume on the drive

#define COPY_BYTES              0x10000u
#define ATTRIBUTE_BYTES         STRATA_BLOCK_SIZE
#define NEW_NAME                "X51.new"       // for as long as it is not whole
#define OLD_NAME                "X51.old"
static StrataVolume *source, *target;
static uint8_t *copyMemory;

static uint32_t timeOfImage(void *context) { (void)context; return wallClockSeconds(); }
static int readImage(void *context, uint32_t firstBlock, uint32_t blockCount, void *memory) {
    (void)context;
    if (!isWithin(firstBlock, blockCount, imageBlocks)) return -X51ErrorInvalid;
    memcpy(memory, imageBytes + (size_t)firstBlock * STRATA_BLOCK_SIZE, (size_t)blockCount * STRATA_BLOCK_SIZE);
    return 0;
}
static int writeImage(void *context, uint32_t firstBlock, uint32_t blockCount, const void *memory) { (void)context; (void)firstBlock; (void)blockCount; (void)memory; return -X51ErrorReadOnly; }
static int flushImage(void *context) { (void)context; return 0; }

static int copyAttributes(uint32_t from, uint32_t to) {
    char *names = kernelAllocate(ATTRIBUTE_BYTES);
    if (!names) return -X51ErrorOutOfMemory;
    int length = strataListAttributes(source, 0, from, names, ATTRIBUTE_BYTES), status = length;
    for (int place = 0; place < length && status >= 0; place += (int)strlen(names + place) + 1) {
        status = strataGetAttribute(source, 0, from, names + place, copyMemory, COPY_BYTES);
        if (status >= 0) status = strataSetAttribute(target, to, names + place, copyMemory, (uint32_t)status);
    }
    kernelRelease(names, ATTRIBUTE_BYTES);
    return status < 0 ? status : 0;
}
static int copyTree(uint32_t from, uint32_t directory, const char *name) {
    StrataNodeInformation information;
    uint32_t node;
    int status = strataNodeInformation(source, 0, from, &information);
    uint32_t kind = information.mode & STRATA_KIND_MASK;
    if (status == 0) status = strataCreate(target, directory, name, (uint32_t)strlen(name), information.mode, information.owner, information.group, kind == STRATA_KIND_DEVICE ? information.parentOrDevice : 0, &node);
    if (status < 0) return status;
    if (kind == STRATA_KIND_DIRECTORY) {
        char child[STRATA_LONGEST_NAME + 1];
        uint32_t cursor = 0, childNode;
        while (status >= 0 && (status = strataNextEntry(source, 0, from, &cursor, &childNode, child)) == 1) status = copyTree(childNode, node, child);
    } else if (kind != STRATA_KIND_DEVICE) {
        for (uint32_t offset = 0; offset < information.size;) {
            status = strataRead(source, 0, from, offset, copyMemory, COPY_BYTES);
            if (status > 0) { int read = status; status = strataWrite(target, node, offset, copyMemory, (uint32_t)read); if (status >= 0 && status != read) status = -X51ErrorNoSpace; }
            if (status <= 0) return status < 0 ? status : -X51ErrorDamaged;
            offset += (uint32_t)status;
        }
    }
    if (status >= 0) status = copyAttributes(from, node);
    return status < 0 ? status : strataSetModifiedTime(target, node, information.modifiedTime);
}

static int removeTree(uint32_t directory, const char *name) {
    uint32_t node, childNode, nodeToFree;
    StrataNodeInformation information;
    int status = strataLookup(target, 0, directory, name, (uint32_t)strlen(name), &node);
    if (status == -X51ErrorNotFound) return 0;
    if (status == 0) status = strataNodeInformation(target, 0, node, &information);
    if (status < 0) return status;
    if ((information.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY) {
        char child[STRATA_LONGEST_NAME + 1];
        for (uint32_t cursor = 0; (status = strataNextEntry(target, 0, node, &cursor, &childNode, child)) == 1; cursor = 0) if ((status = removeTree(node, child)) < 0) break;
        if (status < 0) return status;
    }
    status = strataUnlink(target, directory, name, (uint32_t)strlen(name), &nodeToFree);
    return status == 0 && nodeToFree ? strataFreeNode(target, nodeToFree) : status;
}

static int moveTree(uint32_t from, uint32_t to, const char *name) {
    uint32_t node, nodeToFree, length = (uint32_t)strlen(name);
    int status = strataLookup(target, 0, from, name, length, &node);
    return status == -X51ErrorNotFound ? 0 : status < 0 ? status : strataRename(target, from, name, length, to, name, length, &nodeToFree);
}

static int makeFolder(const char *name, uint32_t *node) { return strataCreate(target, STRATA_ROOT_NODE, name, (uint32_t)strlen(name), STRATA_KIND_DIRECTORY | 0700, 0, 0, 0, node); }

// The old system is whole until the new one is; then they change places in one commit.
static int replaceSystem(void) {
    static const char *const names[] = { "System", "Apps", "dev" };
    uint32_t new, old, node;
    int status = removeTree(STRATA_ROOT_NODE, NEW_NAME);
    if (status == 0) status = removeTree(STRATA_ROOT_NODE, OLD_NAME);
    if (status == 0) status = makeFolder(NEW_NAME, &new);
    if (status == 0) status = makeFolder(OLD_NAME, &old);
    for (uint32_t index = 0; index < 3 && status == 0; index++) {
        status = strataLookup(source, 0, STRATA_ROOT_NODE, names[index], (uint32_t)strlen(names[index]), &node);
        if (status == 0) status = copyTree(node, new, names[index]);
    }
    if (status == 0) status = strataCommit(target);
    if (status == 0) status = strataPrepareForSeveral(target, 512);
    for (uint32_t index = 0; index < 3 && status == 0; index++) {
        status = moveTree(STRATA_ROOT_NODE, old, names[index]);
        if (status == 0) status = moveTree(new, STRATA_ROOT_NODE, names[index]);
    }
    if (status == 0) status = strataCommit(target);
    if (status == 0) status = removeTree(STRATA_ROOT_NODE, OLD_NAME);
    return status == 0 ? removeTree(STRATA_ROOT_NODE, NEW_NAME) : status;
}

static int copyAll(void) {
    char name[STRATA_LONGEST_NAME + 1];
    uint32_t cursor = 0, node;
    int status;
    while ((status = strataNextEntry(source, 0, STRATA_ROOT_NODE, &cursor, &node, name)) == 1) if ((status = copyTree(node, STRATA_ROOT_NODE, name)) < 0) break;
    return status;
}

// 0: the volume on the drive has the system that belongs to this kernel.
static int bringSystem(void) {
    static const char attribute[] = "build";
    const StrataDevice image = { NULL, imageBlocks, readImage, writeImage, flushImage, timeOfImage, storageDevice.allocateMemory, storageDevice.releaseMemory };
    StrataVolumeInformation information;
    char build[BUILD_BYTES] = { 0 };
    uint32_t node, started = uptimeMilliseconds();
    int status = strataMount(&image, 1024, &source);
    if (status < 0) return status;
    strataVolumeInformation(source, &information);
    noteTime(information.committedTime);
    status = strataLookup(source, 0, STRATA_ROOT_NODE, "System", 6, &node);
    if (status == 0) status = strataGetAttribute(source, 0, node, attribute, build, BUILD_BYTES - 1);
    if (status > 0 && memcmp(build, mark.build, BUILD_BYTES) != 0) {
        int isFirst = !mark.build[0];
        kernelPrint(isFirst ? "Drive: X51's volume is made ...\n" : "Drive: its volume gets this kernel's system ...\n");
        copyMemory = kernelAllocate(COPY_BYTES);
        status = !copyMemory ? -X51ErrorOutOfMemory : isFirst ? strataFormat(&storageDevice, information.volumeName) : 0;
        if (status == 0) status = strataMount(&storageDevice, 4096, &target);
        if (status == 0) {
            status = isFirst ? copyAll() : replaceSystem();
            if (status == 0) status = strataUnmount(target);       // commits. After an error it stays as it was, and so does its memory
        }
        if (status == 0) { memcpy(mark.build, build, BUILD_BYTES); status = writeMark(); }
        if (copyMemory) kernelRelease(copyMemory, COPY_BYTES);
        if (status == 0) kernelPrint("Drive: that took %u ms\n", (unsigned)(uptimeMilliseconds() - started));
    }
    strataUnmount(source);
    return status < 0 ? status : 0;
}

// MARK: - The kernel of the system on the drive

#define KERNEL_NAME             "Kernel.m1"     // ./m1.sh: the image, and the sum of it in the last four bytes
#define KERNEL_ROOM             (32u << 20)     // it is read to the end of so much, since it then goes to this one's place
#define MOST_KERNEL_BYTES       (16u << 20)
#define TRY_BLOCK               2u              // behind the marks: the next start is a trial, of /System.next
#define TRY_MARK                "X51 tries it once"

static int writeTry(int isWanted) {
    uint8_t *block = kernelAllocate(STRATA_BLOCK_SIZE);
    if (!block) return -X51ErrorOutOfMemory;
    if (isWanted) memcpy(block, TRY_MARK, sizeof TRY_MARK);
    int status = writeDrive(room.first + TRY_BLOCK, 1, block);
    kernelRelease(block, STRATA_BLOCK_SIZE);
    return status < 0 ? status : flushDrive();
}
static int takeTry(void) {                      // it is gone before anything is tried
    uint8_t *block = kernelAllocate(STRATA_BLOCK_SIZE);
    int isWanted = block && readDrive(room.first + TRY_BLOCK, 1, block) >= 0 && memcmp(block, TRY_MARK, sizeof TRY_MARK) == 0;
    if (block) kernelRelease(block, STRATA_BLOCK_SIZE);
    return isWanted && writeTry(0) >= 0;
}
int prepareTrial(void) { return driveStart ? writeTry(1) : -X51ErrorNotSupported; }

static uint8_t *readKernel(StrataVolume *from, const char *folder, uint8_t *end, uint32_t *byteCount) {
    StrataNodeInformation information;
    uint32_t node, sum;
    if (strataLookup(from, 0, STRATA_ROOT_NODE, folder, (uint32_t)strlen(folder), &node) < 0 || strataLookup(from, 0, node, KERNEL_NAME, sizeof KERNEL_NAME - 1, &node) < 0) return NULL;
    if (strataNodeInformation(from, 0, node, &information) < 0 || information.size < VOLUME_ALIGNMENT || information.size > MOST_KERNEL_BYTES) return NULL;
    uint32_t size = information.size;
    uint8_t *image = end - ((size + PAGE_SIZE - 1) & ~(PAGE_SIZE - 1));
    for (uint32_t offset = 0; offset < size;) {
        int status = strataRead(from, 0, node, offset, image + offset, size - offset < COPY_BYTES ? size - offset : COPY_BYTES);
        if (status <= 0) return NULL;
        offset += (uint32_t)status;
    }
    memcpy(&sum, image + size - sizeof sum, sizeof sum);
    if (memcmp(image + 8, "X51 for the Apple M1", 20) != 0 || sumOf(image, size - sizeof sum) != sum) { kernelPrint("Drive: the kernel in /%s is damaged\n", folder); return NULL; }
    *byteCount = size;
    return image;
}

static void useRoom(void) {
    letDriveBeWritten(room.first, room.count);
    driveStart = room.first + ROOM_ALIGNMENT;
    storageDevice.blockCount = room.count - ROOM_ALIGNMENT < MOST_VOLUME_BLOCKS ? room.count - ROOM_ALIGNMENT : MOST_VOLUME_BLOCKS;
}

// Comes back if there is none that can be started. This one has to do then.
static void startKernelOfDrive(void) {
    StrataVolume *from;
    uint32_t byteCount, node;
    if (!driveIsReady() || readList() < 0 || !findRoom() || !mark.build[0]) return;
    useRoom();
    int isTrial = takeTry();
    uint8_t *memory = allocateProgramPageRow(KERNEL_ROOM / PAGE_SIZE), *image = NULL;
    if (memory && strataMount(&storageDevice, 1024, &from) == 0) {
        if (isTrial) image = readKernel(from, "System.next", memory + KERNEL_ROOM, &byteCount);
        if (!image) {
            isTrial = 0;                        // a trial nobody kept has left the one before it there
            image = readKernel(from, strataLookup(from, 0, STRATA_ROOT_NODE, "System.before", 13, &node) == 0 ? "System.before" : "System", memory + KERNEL_ROOM, &byteCount);
        }
        strataUnmount(from);
    }
    if (image) {
        kernelPrint(isTrial ? "Drive: its new kernel is tried\n" : "Drive: its kernel goes on\n");
        startOtherKernel(image, byteCount, isTrial);
    }
    driveStart = 0;
    kernelPrint("Drive: there is no kernel to start\n");
}

static int useDrive(void) {
    if (!driveIsReady()) return 0;
    int status = readList();
    if (status < 0) { kernelPrint("Drive: its list of partitions is not one X51 knows: error %d\n", -status); return 0; }
    if (!findRoom()) return 0;
    if (!imageBytes && !mark.build[0]) { kernelPrint("Drive: X51 has room there, but no volume yet.\n"); return 0; }
    useRoom();
    status = imageBytes ? bringSystem() : 0;
    if (status < 0) { kernelPrint("Drive: its volume cannot be used: error %d\n", -status); return 0; }
    kernelPrint("The volume is on the drive, %u MB.\n", (unsigned)(storageDevice.blockCount / 256));
    return 1;
}

int prepareStorage(void) {
    const uint64_t *head = kernelAddress(volumeAddress);
    uint64_t end = bootArguments.endOfData;
    if (volumeAddress + VOLUME_ALIGNMENT > end || head[0] != VOLUME_MARK || head[1] > end - volumeAddress - VOLUME_ALIGNMENT) kernelPrint("No volume came with this kernel.\n");
    else {
        imageBytes = (uint8_t *)head + VOLUME_ALIGNMENT;
        imageBlocks = (uint32_t)(head[1] / STRATA_BLOCK_SIZE);
    }
    int hasTree = openDeviceTree();
    int isStarter = hasTree && !imageBytes && startFlags & START_IS_STARTER;
    if (isStarter) { startDrive(); startKernelOfDrive(); startOtherProcessors(1); startSockets(); }
    else if (hasTree) { startSockets(); startDrive(); }      // a display behind Thunderbolt takes longest
    startUsb();
    if (hasTree) { startEthernet(); startGpu(); startSound(); startFirstMonitor(); prepareNetwork(); }
    if (hasTree && useDrive()) return 0;
    if (!imageBytes) return -X51ErrorNotFound;
    useMemory();
    return 0;
}
