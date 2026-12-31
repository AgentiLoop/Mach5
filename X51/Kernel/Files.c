// Files, as programs see them: paths, descriptors, and the calls on both. Names lead into
// the Strata volume; the volume's layers appear, read-only, under /Layers.
#include "Kernel.h"

static StrataVolume *volume;
static int volumeIsLocked;

#define VOLUME_CACHE_BLOCKS 4096u       // 16 MiB
#define COMMIT_INTERVAL_MILLISECONDS 3000u
#define LAYERS_NODE 0xFFFFFFFEu         // the directory of layers, which is not in any tree
#define CREATION_MASK 022u

static const Location volumeRoot = { 0, STRATA_ROOT_NODE };

// Strata runs one call at a time, and its device calls sleep.
static void lockVolume(void) {
    while (volumeIsLocked) sleepOn(&volumeIsLocked, 0, 0);
    volumeIsLocked = 1;
}
static void unlockVolume(void) { volumeIsLocked = 0; wakeSleepers(&volumeIsLocked); }

static void makeRoom(void);

static void commitRegularly(void) {
    static const char timer;
    for (;;) {
        sleepOn(&timer, 0, readTimeBase() + ticksFromMilliseconds(COMMIT_INTERVAL_MILLISECONDS));
        if (!strataHasUncommittedChanges(volume)) continue;
        lockVolume();
        makeRoom();
        int status = strataCommit(volume);
        unlockVolume();
        if (status < 0) kernelPrint("The volume could not be saved: error %d\n", -status);
    }
}

// MARK: - A new system on trial. It is /System.next until a start that is a trial, and the one before it is /System.before
// until somebody keeps the new one: a usual start that finds that takes it back. The same with /Apps.

static int rootHas(const char *name) {
    uint32_t node;
    return strataLookup(volume, 0, STRATA_ROOT_NODE, name, (uint32_t)strlen(name), &node) == 0;
}
static int renameInRoot(const char *from, const char *to) {
    uint32_t nodeToFree;
    if (!rootHas(from)) return 0;
    if (rootHas(to)) return -X51ErrorExists;
    return strataRename(volume, STRATA_ROOT_NODE, from, (uint32_t)strlen(from), STRATA_ROOT_NODE, to, (uint32_t)strlen(to), &nodeToFree);
}

static void chooseSystem(void) {
    uint32_t secondsLeft;
    int status = 0;
    lockVolume();
    if (isTrialStart(&secondsLeft)) {
        if (!rootHas("System.next") || rootHas("System.before") || rootHas("Apps.before")) { unlockVolume(); kernelPrint("On trial: this kernel.\n"); return; }
        status = renameInRoot("System", "System.before");
        if (status == 0) status = renameInRoot("System.next", "System");
        if (status == 0 && rootHas("Apps.next")) {
            status = renameInRoot("Apps", "Apps.before");
            if (status == 0) status = renameInRoot("Apps.next", "Apps");
        }
        kernelPrint("On trial: this kernel and a new system.\n");
    } else if (rootHas("System.before")) {
        status = renameInRoot("System", "System.failed");
        if (status == 0) status = renameInRoot("System.before", "System");
        if (status == 0 && rootHas("Apps.before")) {
            status = renameInRoot("Apps", "Apps.failed");
            if (status == 0) status = renameInRoot("Apps.before", "Apps");
        }
        kernelPrint("Nobody kept the new system: the one before it is back.\n");
    }
    if (status == 0) status = strataCommit(volume);
    unlockVolume();
    if (status < 0) kernelPrint("The system could not be changed: error %d\n", -status);
}

int keepNewSystem(void) {
    lockVolume();
    int status = renameInRoot("Apps.before", "Apps.old");
    if (status == 0) status = renameInRoot("System.before", "System.old");
    if (status == 0) status = strataCommit(volume);
    unlockVolume();
    return status;
}

// MARK: - Panics of earlier starts. The file is not in /System, which every update replaces.

#define PANICS_NAME "System.panics"

static int addToPanics(const char *text, uint32_t byteCount) {
    uint32_t node;
    StrataNodeInformation information;
    int status = strataLookup(volume, 0, STRATA_ROOT_NODE, PANICS_NAME, sizeof PANICS_NAME - 1, &node);
    if (status == -X51ErrorNotFound) status = strataCreate(volume, STRATA_ROOT_NODE, PANICS_NAME, sizeof PANICS_NAME - 1, STRATA_KIND_FILE | 0644, 0, 0, 0, &node);
    if (status == 0) status = strataNodeInformation(volume, 0, node, &information);
    if (status == 0 && (information.mode & STRATA_KIND_MASK) != STRATA_KIND_FILE) status = -X51ErrorInvalid;
    if (status == 0) status = strataWrite(volume, node, information.size, text, byteCount);
    return status < 0 ? status : (uint32_t)status == byteCount ? 0 : -X51ErrorNoSpace;
}

static void describeTime(char text[24], uint32_t seconds) {
    static const uint8_t lengths[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
    uint32_t day = seconds / 86400, year = 1970, month = 0, second = seconds % 86400;
    for (;; year++) {
        uint32_t days = year % 4 ? 365 : 366;       // until 2100, before which the seconds end
        if (day < days) break;
        day -= days;
    }
    for (;; month++) {
        uint32_t days = lengths[month] + (month == 1 && year % 4 == 0);
        if (day < days) break;
        day -= days;
    }
    formatText(text, 24, "%u-%02u-%02u %02u:%02u:%02u", (unsigned)year, (unsigned)month + 1, (unsigned)day + 1, (unsigned)(second / 3600), (unsigned)(second / 60 % 60), (unsigned)(second % 60));
}

static void writeKeptPanic(void) {
    uint32_t byteCount, start, seconds;
    const char *text = readKeptPanic(&byteCount, &start, &seconds);
    if (!text) return;
    char time[24], head[64], line[160];
    describeTime(time, seconds);
    while (text[start] == '\n') start++;
    copyText(line, text + start, sizeof line);
    for (char *end = line; *end; end++) if (*end == '\n') { *end = 0; break; }
    int headLength = formatText(head, sizeof head, "==== %s\n", time);
    lockVolume();
    int status = addToPanics(head, (uint32_t)headLength);
    if (status == 0) status = addToPanics(text, byteCount);
    if (status == 0) status = addToPanics("\n", 1);
    if (status == 0) status = strataCommit(volume);
    unlockVolume();
    kernelPrint("The last start ended at %s: %s\n", time, line);
    if (status < 0) { kernelPrint("That could not be written to /" PANICS_NAME ": error %d\n", -status); return; }
    kernelPrint("All of it is in /" PANICS_NAME ".\n");
    forgetKeptPanic();
}

static void openToAll(const char *name) { // a device that everybody may write to now
    uint32_t directory, node;
    StrataNodeInformation information;
    lockVolume();
    if (strataLookup(volume, 0, STRATA_ROOT_NODE, "dev", 3, &directory) == 0 && strataLookup(volume, 0, directory, name, (uint32_t)strlen(name), &node) == 0
        && strataNodeInformation(volume, 0, node, &information) == 0 && (information.mode & 0777) != 0666) strataSetPermissions(volume, node, 0666);
    unlockVolume();
}

// Runs in the first process, since mounting sleeps.
void initializeFiles(void) {
    uint32_t started = uptimeMilliseconds();
    int status = prepareStorage();
    if (status < 0) panic("there is no volume: error %d", -status);
    status = strataMount(&storageDevice, VOLUME_CACHE_BLOCKS, &volume);
    if (status < 0) panic("the volume cannot be mounted: error %d", -status);
    StrataVolumeInformation information;
    strataVolumeInformation(volume, &information);
    noteTime(information.committedTime);
    kernelPrint("Volume \"%s\", generation %u, %u of %u blocks free, mounted in %u ms\n", information.volumeName, (unsigned)information.generation,
                (unsigned)information.freeBlockCount, (unsigned)information.blockCount, (unsigned)(uptimeMilliseconds() - started));
    chooseSystem();
    writeKeptPanic();
    if (addDeviceNode("controllers", X51DeviceControllers, 0666) == -X51ErrorExists) openToAll("controllers");     // a volume made before there were any lacks it; and once it was only read
    currentProcess->workingDirectory = volumeRoot;
    holdNode(volumeRoot);
    startKernelProcess("volume saver", commitRegularly);
}

void synchronizeVolume(void) {
    lockVolume();
    strataCommit(volume);
    unlockVolume();
}

// MARK: - Nodes in use

// A file whose last name is taken away lives on until nothing holds it.
typedef struct HeldNode { uint32_t node, holdCount; int isNameless; struct HeldNode *next; } HeldNode;
static HeldNode *heldNodes;
static uint32_t viewHoldCounts[STRATA_MAXIMUM_LAYERS + 1];

static HeldNode *findHeldNode(uint32_t node) {
    HeldNode *held = heldNodes;
    while (held && held->node != node) held = held->next;
    return held;
}

void holdNode(Location location) {
    viewHoldCounts[location.view]++;
    if (location.view != 0) return;
    HeldNode *held = findHeldNode(location.node);
    if (!held) {
        held = kernelAllocate(sizeof *held);
        if (!held) panic("no memory to hold a file");
        held->node = location.node;
        held->next = heldNodes;
        heldNodes = held;
    }
    held->holdCount++;
}

void releaseNode(Location location) {
    viewHoldCounts[location.view]--;
    if (location.view != 0) return;
    HeldNode *held = findHeldNode(location.node);
    if (!held || --held->holdCount) return;
    HeldNode **link = &heldNodes;
    while (*link != held) link = &(*link)->next;
    *link = held->next;
    int isNameless = held->isNameless;
    kernelRelease(held, sizeof *held);
    if (!isNameless) return;
    lockVolume();
    strataFreeNode(volume, location.node);
    unlockVolume();
}

// The volume is locked. `node`, unless 0, has no name any more.
static void freeOrKeep(uint32_t node) {
    if (node == 0) return;
    HeldNode *held = findHeldNode(node);
    if (held) held->isNameless = 1; else strataFreeNode(volume, node);
}

// MARK: - Older versions. The volume is locked, and a version that cannot be kept stops nobody.

static void keepVersion(uint32_t directory, const char *name, uint32_t node, StrataKeeping keeping) {
    uint32_t nodeToFree;
    strataKeepVersion(volume, directory, name, node, keeping, &nodeToFree);
    freeOrKeep(nodeToFree);
}

// Before a file that was opened without emptying it is changed for the first time.
static void keepBeforeChange(OpenFile *file) {
    uint32_t node, directory = file->unkeptDirectory;
    file->unkeptDirectory = 0;
    if (directory && strataLookup(volume, 0, directory, file->unkeptName, (uint32_t)strlen(file->unkeptName), &node) == 0 && node == file->location.node) {
        keepVersion(directory, file->unkeptName, node, StrataKeepCopy);
    }
}

// The oldest versions go while the volume is short of space, not all of them at once.
static void makeRoom(void) {
    uint32_t nodes[STRATA_NODES_DROPPED_AT_ONCE];
    for (int round = 0; round < 8 && strataIsShortOfSpace(volume); round++) {
        int count = strataDropOldVersions(volume, nodes);
        if (count <= 0) return;
        for (int index = 0; index < count; index++) freeOrKeep(nodes[index]);
    }
}

// MARK: - Paths. The volume is locked throughout.

static int nodeInformation(Location location, StrataNodeInformation *information) {
    if (location.node == LAYERS_NODE) {
        int status = strataNodeInformation(volume, 0, STRATA_ROOT_NODE, information); // its times are the root's
        if (status < 0) return status;
        information->size = information->dataBlockCount = information->attributeBytes = 0;
        information->nodeNumber = LAYERS_NODE;
        information->mode = STRATA_KIND_DIRECTORY | 0555;
        information->linkCount = 1;
        return 0;
    }
    return strataNodeInformation(volume, location.view, location.node, information);
}

int mayAccess(const StrataNodeInformation *information, uint32_t wantedPermissions) {
    if (currentProcess->user == 0) return 0;
    uint32_t permissions = information->mode & 0777;
    if (information->owner == currentProcess->user) permissions >>= 6;
    else if (information->group == currentProcess->group) permissions >>= 3;
    return (permissions & wantedPermissions) == wantedPermissions ? 0 : -X51ErrorAccessDenied;
}

static int isName(const char *name, uint32_t length, const char *expected) {
    return strlen(expected) == length && memcmp(name, expected, length) == 0;
}

static int lookupIn(Location directory, const char *name, uint32_t length, Location *result) {
    if (directory.node == LAYERS_NODE) {
        if (isName(name, length, ".")) { *result = directory; return 0; }
        if (isName(name, length, "..")) { *result = volumeRoot; return 0; }
        StrataLayerInformation layer;
        for (uint32_t index = 0; strataLayerAt(volume, index, &layer) == 1; index++) {
            if (isName(name, length, layer.name)) { *result = (Location){ layer.view, STRATA_ROOT_NODE }; return 0; }
        }
        return -X51ErrorNotFound;
    }
    if (directory.node == STRATA_ROOT_NODE) {
        if (directory.view != 0 && isName(name, length, "..")) { *result = (Location){ 0, LAYERS_NODE }; return 0; }
        if (directory.view == 0 && isName(name, length, X51_LAYERS_DIRECTORY)) { *result = (Location){ 0, LAYERS_NODE }; return 0; }
    }
    result->view = directory.view;
    return strataLookup(volume, directory.view, directory.node, name, length, &result->node);
}

typedef struct {
    Location location;
    StrataNodeInformation information;
    Location parent;                        // where the last name is, or would go
    char name[STRATA_LONGEST_NAME + 1];     // empty for the root itself
} FoundPath;

// Follows `path`. With -X51ErrorNotFound, a parent whose view is not NO_VIEW means that only
// the last name is missing.
#define NO_VIEW 0xFFFFFFFFu
static int findPath(const char *path, int followsLastLink, FoundPath *found) {
    char *remaining = kernelAllocate(X51_LONGEST_PATH * 2);
    if (!remaining) return -X51ErrorOutOfMemory;
    copyText(remaining, path, X51_LONGEST_PATH);
    uint32_t position = 0, linkCount = 0;
    int status = path[0] ? 0 : -X51ErrorNotFound;
    found->location = path[0] == '/' ? volumeRoot : currentProcess->workingDirectory;
    found->parent.view = NO_VIEW;
    found->name[0] = 0;
    if (status == 0) status = nodeInformation(found->location, &found->information);
    while (status == 0) {
        while (remaining[position] == '/') position++;
        if (!remaining[position]) break;
        uint32_t length = 0;
        while (remaining[position + length] && remaining[position + length] != '/') length++;
        const char *name = remaining + position;
        position += length;
        uint32_t rest = position;
        while (remaining[rest] == '/') rest++;
        int isLast = !remaining[rest];
        found->parent.view = NO_VIEW;
        if ((found->information.mode & STRATA_KIND_MASK) != STRATA_KIND_DIRECTORY) { status = -X51ErrorNotDirectory; break; }
        if (length > STRATA_LONGEST_NAME) { status = -X51ErrorNameTooLong; break; }
        status = mayAccess(&found->information, 1);
        if (status < 0) break;
        Location directory = found->location, child;
        if (isLast) {
            found->parent = directory;
            memcpy(found->name, name, length);
            found->name[length] = 0;
        }
        status = lookupIn(directory, name, length, &child);
        StrataNodeInformation childInformation;
        if (status == 0) status = nodeInformation(child, &childInformation);
        if (status < 0) break;
        if ((childInformation.mode & STRATA_KIND_MASK) == STRATA_KIND_LINK && (!isLast || followsLastLink)) {
            // The link's target takes the place of its name.
            uint32_t restLength = (uint32_t)strlen(remaining + position);
            if (++linkCount > 16) { status = -X51ErrorTooManySymbolicLinks; break; }
            if (childInformation.size + restLength + 1 > X51_LONGEST_PATH) { status = -X51ErrorNameTooLong; break; }
            memmove(remaining + childInformation.size, remaining + position, restLength + 1);
            status = strataRead(volume, child.view, child.node, 0, remaining, childInformation.size);
            if (status < 0) break;
            status = 0;
            position = 0;
            if (remaining[0] == '/') { found->location = volumeRoot; status = nodeInformation(volumeRoot, &found->information); }
            continue;
        }
        found->location = child;
        found->information = childInformation;
    }
    kernelRelease(remaining, X51_LONGEST_PATH * 2);
    return status;
}

static int findUserPath(UserAddress pathAddress, int followsLastLink, FoundPath *found) {
    char *path = kernelAllocate(X51_LONGEST_PATH);
    if (!path) return -X51ErrorOutOfMemory;
    int status = copyTextFromUser(path, pathAddress, X51_LONGEST_PATH);
    if (status >= 0) status = findPath(path, followsLastLink, found);
    else found->parent.view = NO_VIEW;
    kernelRelease(path, X51_LONGEST_PATH);
    return status;
}

// Whether names in `directory` may be taken away.
static int mayRemoveFrom(Location directory) {
    StrataNodeInformation information;
    if (directory.view != 0 || directory.node == LAYERS_NODE) return -X51ErrorReadOnly;
    int status = nodeInformation(directory, &information);
    return status < 0 ? status : mayAccess(&information, 2 | 1);
}

// Whether names in it may be changed. Versions can go, but nothing else happens to them.
static int mayChangeDirectory(Location directory) {
    int status = mayRemoveFrom(directory);
    return status == 0 && strataIsInVersions(volume, directory.node) ? -X51ErrorReadOnly : status;
}

// Finds where a new name goes. The name must not exist.
static int findNewName(UserAddress pathAddress, FoundPath *found) {
    int status = findUserPath(pathAddress, 0, found);
    if (status == 0) return -X51ErrorExists;
    if (status != -X51ErrorNotFound || found->parent.view == NO_VIEW) return status;
    return mayChangeDirectory(found->parent);
}

// Finds something whose contents or attributes are to be changed.
static int findToChange(UserAddress pathAddress, FoundPath *found) {
    int status = findUserPath(pathAddress, 1, found);
    if (status < 0) return status;
    if (found->location.view != 0 || found->location.node == LAYERS_NODE) return -X51ErrorReadOnly;
    return found->parent.view == 0 && strataIsInVersions(volume, found->parent.node) ? -X51ErrorReadOnly : 0;
}

static int isOwner(const StrataNodeInformation *information) { return currentProcess->user == 0 || currentProcess->user == information->owner; }

int openVolumeNode(const char *path, Location *location, StrataNodeInformation *information) {
    FoundPath found;
    lockVolume();
    int status = findPath(path, 1, &found);
    if (status == 0) { *location = found.location; *information = found.information; holdNode(found.location); }
    unlockVolume();
    return status;
}

int readVolumeNode(Location location, uint32_t offset, void *memory, uint32_t byteCount) {
    lockVolume();
    int status = strataRead(volume, location.view, location.node, offset, memory, byteCount);
    unlockVolume();
    return status;
}

// MARK: - Descriptors

int findFile(int32_t descriptor, OpenFile **file) {
    if (descriptor < 0 || descriptor >= X51_OPEN_FILE_LIMIT || !currentProcess->files[descriptor]) return -X51ErrorBadDescriptor;
    *file = currentProcess->files[descriptor];
    return 0;
}

int fileFromDescriptor(int32_t descriptor, OpenFile **file) {
    int status = findFile(descriptor, file);
    if (status == 0 && currentProcess->threadCount > 1) { (*file)->holdCount++; currentThread->usedFile = *file; }
    return status;
}

void releaseUsedFile(void) {
    OpenFile *file = currentThread->usedFile;
    currentThread->usedFile = NULL;
    if (file) releaseFile(file);
}

static int addDescriptor(OpenFile *file, int32_t lowest) {
    for (int32_t descriptor = lowest; descriptor < X51_OPEN_FILE_LIMIT; descriptor++) {
        if (currentProcess->files[descriptor]) continue;
        currentProcess->files[descriptor] = file;
        currentProcess->closesOnExecute[descriptor] = (file->flags & X51_OPEN_CLOSE_ON_EXECUTE) != 0;
        return descriptor;
    }
    return -X51ErrorTooManyFiles;
}

static OpenFile *createFile(OpenFileKind kind, uint32_t flags) {
    OpenFile *file = kernelAllocate(sizeof *file);
    if (!file) return NULL;
    file->kind = kind;
    file->flags = flags;
    file->holdCount = 1;
    return file;
}

// Gives `file` a descriptor, or closes it if there is none left.
static int finishOpening(OpenFile *file) {
    if (!file) return -X51ErrorOutOfMemory;
    int descriptor = addDescriptor(file, 0);
    if (descriptor < 0) releaseFile(file);
    return descriptor;
}

static void closeChannelEnd(Channel *channel, uint32_t end) {
    closePipeEnd(channel->pipes[end], 0);
    closePipeEnd(channel->pipes[1 - end], 1);
    if (--channel->endCount == 0) kernelRelease(channel, sizeof *channel);
}

static Port *allPorts;

static void closePort(Port *port) {
    Port **link = &allPorts;
    while (*link != port) link = &(*link)->next;
    *link = port->next;
    for (uint32_t index = 0; index < port->waitingCount; index++) closeChannelEnd(port->waiting[index], 0);
    kernelRelease(port, sizeof *port);
}

void releaseFile(OpenFile *file) {
    if (--file->holdCount) return;
    switch (file->kind) {
    case FileVolumeNode: releaseNode(file->location); break;
    case FileDevice:
        if (file->deviceNumber == X51DeviceWeb) closeWebView(file->webView);
        if (file->deviceNumber == X51DeviceFacet) closeFacet(file->facet);
        if (file->deviceNumber == X51DeviceClipboard && file->flags & X51_OPEN_WRITE && file->offset) finishClipboard();
        if (file->deviceNumber == X51DeviceControllers && file->offset) stopRumbling();
        if (file->driverDevice) closeDriverDevice(file->driverDevice);
        break;
    case FilePipe: closePipeEnd(file->pipe, (file->flags & X51_OPEN_WRITE) != 0); break;
    case FileTerminal: releaseTerminal(file->terminal); break;
    case FileTerminalController:
        hangUpTerminal(file->terminal);
        closePipeEnd(file->terminal->output, 0);
        releaseTerminal(file->terminal);
        break;
    case FilePort: closePort(file->port); break;
    case FileChannel: closeChannelEnd(file->channel, file->channelEnd); break;
    case FileConnection: closeConnection(file->connection); break;
    }
    kernelRelease(file, sizeof *file);
}

int closeDescriptor(int32_t descriptor) {
    OpenFile *file;
    int status = findFile(descriptor, &file);
    if (status < 0) return status;
    currentProcess->files[descriptor] = NULL;
    releaseFile(file);
    return 0;
}

void closeAllFiles(Process *process) {
    for (int descriptor = 0; descriptor < X51_OPEN_FILE_LIMIT; descriptor++) {
        OpenFile *file = process->files[descriptor];
        process->files[descriptor] = NULL;
        if (file) releaseFile(file);
    }
}

int duplicateDescriptor(int32_t descriptor, int32_t wantedDescriptor) {
    OpenFile *file;
    int status = findFile(descriptor, &file);
    if (status < 0) return status;
    if (wantedDescriptor >= X51_OPEN_FILE_LIMIT) return -X51ErrorBadDescriptor;
    if (wantedDescriptor == descriptor) return descriptor;
    file->holdCount++;
    if (wantedDescriptor < 0) {
        status = addDescriptor(file, 0);
        if (status < 0) releaseFile(file); else currentProcess->closesOnExecute[status] = 0;
        return status;
    }
    OpenFile *replaced = currentProcess->files[wantedDescriptor];
    currentProcess->files[wantedDescriptor] = file;
    currentProcess->closesOnExecute[wantedDescriptor] = 0;
    if (replaced) releaseFile(replaced);
    return wantedDescriptor;
}

// The volume is locked. Makes a file or changes an old one as `flags` say.
static int openInVolume(UserAddress pathAddress, uint32_t flags, uint32_t permissions, FoundPath *found) {
    int changes = (flags & (X51_OPEN_WRITE | X51_OPEN_TRUNCATE)) != 0;
    int status = findUserPath(pathAddress, 1, found);
    if (status == -X51ErrorNotFound && flags & X51_OPEN_CREATE && found->parent.view != NO_VIEW) {
        status = mayChangeDirectory(found->parent);
        if (status < 0) return status;
        uint32_t node;
        status = strataCreate(volume, found->parent.node, found->name, (uint32_t)strlen(found->name), STRATA_KIND_FILE | (permissions & 0777 & ~CREATION_MASK),
                              currentProcess->user, currentProcess->group, 0, &node);
        if (status < 0) return status;
        found->location = (Location){ 0, node };
        return nodeInformation(found->location, &found->information);
    }
    if (status < 0) return status;
    if (flags & X51_OPEN_CREATE && flags & X51_OPEN_EXCLUSIVE) return -X51ErrorExists;
    uint32_t kind = found->information.mode & STRATA_KIND_MASK;
    if (kind == STRATA_KIND_DIRECTORY && changes) return -X51ErrorIsDirectory;
    if (changes && kind != STRATA_KIND_DEVICE && found->location.view != 0) return -X51ErrorReadOnly;
    int isNamed = found->parent.view == 0;
    if (changes && isNamed && strataIsInVersions(volume, found->parent.node)) return -X51ErrorReadOnly;
    status = mayAccess(&found->information, (flags & X51_OPEN_READ ? 4 : 0) | (changes ? 2 : 0));
    if (status == 0 && flags & X51_OPEN_TRUNCATE && kind == STRATA_KIND_FILE && found->information.size) {
        if (isNamed) keepVersion(found->parent.node, found->name, found->location.node, StrataKeepContents);
        status = strataResize(volume, found->location.node, 0);
    }
    return status;
}

int openFile(UserAddress pathAddress, uint32_t flags, uint32_t permissions) {
    FoundPath found;
    if (!(flags & (X51_OPEN_READ | X51_OPEN_WRITE))) return -X51ErrorInvalid;
    OpenFile *file = createFile(FileDevice, flags);
    if (!file) return -X51ErrorOutOfMemory;
    lockVolume();
    int status = openInVolume(pathAddress, flags, permissions, &found);
    if (status == 0 && (found.information.mode & STRATA_KIND_MASK) != STRATA_KIND_DEVICE) {
        file->kind = FileVolumeNode;
        file->location = found.location;
        holdNode(found.location);
        if (flags & X51_OPEN_WRITE && !(flags & X51_OPEN_TRUNCATE) && found.information.size && found.parent.view == 0) {
            file->unkeptDirectory = found.parent.node;
            copyText(file->unkeptName, found.name, sizeof file->unkeptName);
        }
    }
    unlockVolume();
    if (status < 0) { kernelRelease(file, sizeof *file); return status; }
    if (file->kind == FileDevice) {
        file->deviceNumber = found.information.parentOrDevice;
        if (file->deviceNumber == X51DeviceConsole || file->deviceNumber == X51DeviceTerminal) {
            Terminal *terminal = file->deviceNumber == X51DeviceConsole ? &consoleTerminal : currentProcess->terminal;
            if (!terminal) { kernelRelease(file, sizeof *file); return -X51ErrorNotFound; }
            file->kind = FileTerminal;
            file->terminal = terminal;
            terminal->holdCount++;
        }
        if (file->deviceNumber == X51DeviceWeb) {
            status = openWebView();
            if (status < 0) { kernelRelease(file, sizeof *file); return status; }
            file->webView = (uint32_t)status;
        }
        if (file->deviceNumber == X51DeviceFacet) {
            status = openFacet();
            if (status < 0) { kernelRelease(file, sizeof *file); return status; }
            file->facet = (uint32_t)status;
        }
        if (file->deviceNumber >= X51_FIRST_DRIVER_DEVICE) {
            status = openDriverDevice(file->deviceNumber, &file->driverDevice);
            if (status < 0) { kernelRelease(file, sizeof *file); return status; }
        }
    }
    return finishOpening(file);
}

// Text that is too long is given up as a whole.
static int useClipboard(OpenFile *file, UserAddress address, uint32_t byteCount, int isWriting) {
    int status = isWriting ? writeClipboard(address, byteCount, file->offset) : readClipboard(address, byteCount, file->offset);
    if (status >= 0) file->offset += (uint32_t)status; else file->offset = 0;
    return status;
}

static int readDevice(OpenFile *file, UserAddress address, uint32_t byteCount) {
    if (file->driverDevice) return useDriverDevice(file->driverDevice, address, byteCount, &file->offset, (file->flags & X51_OPEN_NONBLOCKING) != 0, 0);
    switch (file->deviceNumber) {
    case X51DeviceNull: return 0;
    case X51DeviceZero: memset((void *)address, 0, byteCount); return (int)byteCount;
    case X51DeviceInput: return readInputEvents(address, byteCount, file->flags & X51_OPEN_NONBLOCKING);
    case X51DeviceControllers: return readControllers(address, byteCount);
    case X51DeviceMessages: return readMessages((uint8_t *)address, byteCount, &file->offset);
    case X51DeviceRandom: return readRandomBytes((uint8_t *)address, byteCount);
    case X51DeviceWeb: return readWebView(file->webView, address, byteCount, file->flags & X51_OPEN_NONBLOCKING);
    case X51DeviceClipboard: return useClipboard(file, address, byteCount, 0);
    default: return -X51ErrorDevice;
    }
}

static int readController(OpenFile *file, uint8_t *bytes, uint32_t capacity, int isNonblocking) {
    Terminal *terminal = file->terminal;
    while (terminal->output->queue.count == 0) {
        if (terminal->holdCount == 1) return 0; // no program is left on it
        if (isNonblocking) return -X51ErrorWouldBlock;
        int status = sleepOn(terminal->output, 1, 0);
        if (status < 0) return status;
    }
    uint32_t count = takeFromQueue(&terminal->output->queue, bytes, capacity);
    notifyStream(terminal->output);
    return (int)count;
}

int readDescriptor(int32_t descriptor, UserAddress address, uint32_t byteCount) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (!(file->flags & X51_OPEN_READ)) return -X51ErrorBadDescriptor;
    if (byteCount > 0x7FFFFFFF) return -X51ErrorInvalid;
    if (file->kind == FileVolumeNode) {
        // No more of the program's memory than there is file to put in it.
        StrataNodeInformation information;
        lockVolume();
        status = nodeInformation(file->location, &information);
        if (status == 0 && (information.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY) status = -X51ErrorIsDirectory;
        if (status == 0) {
            uint32_t available = file->offset < information.size ? information.size - file->offset : 0;
            if (byteCount > available) byteCount = available;
            status = prepareUserMemory(address, byteCount, 1);
        }
        if (status == 0 && byteCount) status = strataRead(volume, file->location.view, file->location.node, file->offset, (void *)address, byteCount);
        if (status > 0) file->offset += (uint32_t)status;
        unlockVolume();
        return status;
    }
    if (byteCount == 0) return 0;
    status = prepareUserMemory(address, byteCount, 1);
    if (status < 0) return status;
    int isNonblocking = (file->flags & X51_OPEN_NONBLOCKING) != 0;
    uint8_t *bytes = (uint8_t *)address;
    switch (file->kind) {
    case FileDevice: return readDevice(file, address, byteCount);
    case FilePipe: return readPipe(file->pipe, bytes, byteCount, isNonblocking);
    case FileTerminal: return readTerminal(file->terminal, bytes, byteCount, isNonblocking);
    case FileTerminalController: return readController(file, bytes, byteCount, isNonblocking);
    case FileConnection: return readConnection(file->connection, bytes, byteCount, isNonblocking);
    case FileChannel: return readPipe(file->channel->pipes[file->channelEnd], bytes, byteCount, isNonblocking);
    default: return -X51ErrorInvalid;
    }
}

int writeDescriptor(int32_t descriptor, UserAddress address, uint32_t byteCount) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (!(file->flags & X51_OPEN_WRITE)) return -X51ErrorBadDescriptor;
    if (byteCount > 0x7FFFFFFF) return -X51ErrorInvalid;
    if (byteCount == 0) return 0;
    status = prepareUserMemory(address, byteCount, 0);
    if (status < 0) return status;
    int isNonblocking = (file->flags & X51_OPEN_NONBLOCKING) != 0;
    const uint8_t *bytes = (const uint8_t *)address;
    switch (file->kind) {
    case FileVolumeNode: {
        StrataNodeInformation information;
        lockVolume();
        status = nodeInformation(file->location, &information);
        if (status == 0 && file->flags & X51_OPEN_APPEND) file->offset = information.size;
        if (status == 0) {
            keepBeforeChange(file);
            status = strataWrite(volume, file->location.node, file->offset, bytes, byteCount);
        }
        if (status == -X51ErrorNoSpace) { // old versions are not worth more than new files
            makeRoom();
            status = strataWrite(volume, file->location.node, file->offset, bytes, byteCount);
        }
        if (status > 0) file->offset += (uint32_t)status;
        unlockVolume();
        return status;
    }
    case FileDevice:
        if (file->driverDevice) return useDriverDevice(file->driverDevice, address, byteCount, &file->offset, isNonblocking, 1);
        if (file->deviceNumber == X51DeviceWeb) return writeWebView(file->webView, address, byteCount);
        if (file->deviceNumber == X51DeviceFacet) return writeFacet(file->facet, address, byteCount);
        if (file->deviceNumber == X51DeviceSound) return playSound(address, byteCount, (file->flags & X51_OPEN_APPEND) != 0);
        if (file->deviceNumber == X51DeviceClipboard) return useClipboard(file, address, byteCount, 1);
        if (file->deviceNumber == X51DeviceControllers) { int status = writeControllers(address, byteCount); if (status > 0) file->offset = 1; return status; }     // offset: it has to be stopped at the end
        return file->deviceNumber == X51DeviceNull || file->deviceNumber == X51DeviceZero ? (int)byteCount : -X51ErrorDevice;
    case FilePipe: return writePipe(file->pipe, bytes, byteCount, isNonblocking);
    case FileTerminal: return writeTerminal(file->terminal, bytes, byteCount, isNonblocking);
    case FileTerminalController: typeAtTerminal(file->terminal, bytes, byteCount); return (int)byteCount;
    case FileConnection: return writeConnection(file->connection, bytes, byteCount, isNonblocking);
    case FileChannel: return writePipe(file->channel->pipes[1 - file->channelEnd], bytes, byteCount, isNonblocking);
    default: return -X51ErrorInvalid;
    }
}

static int pipeReadiness(const Pipe *readPipeEnd, const Pipe *writePipeEnd) {
    int ready = 0;
    if (readPipeEnd && (readPipeEnd->queue.count || readPipeEnd->writerCount == 0)) ready |= X51_POLL_READ;
    if (readPipeEnd && readPipeEnd->writerCount == 0) ready |= X51_POLL_HANGUP;
    if (writePipeEnd && (queueSpace(&writePipeEnd->queue) || writePipeEnd->readerCount == 0)) ready |= X51_POLL_WRITE;
    if (writePipeEnd && writePipeEnd->readerCount == 0) ready |= X51_POLL_HANGUP;
    return ready;
}

int fileReadiness(OpenFile *file) {
    Terminal *terminal = file->terminal;
    switch (file->kind) {
    case FileDevice:
        if (file->driverDevice) return driverDeviceReadiness(file->driverDevice);
        if (file->deviceNumber == X51DeviceWeb) return (webViewIsWaiting(file->webView) ? X51_POLL_READ : 0) | X51_POLL_WRITE;
        return (file->deviceNumber != X51DeviceInput || inputIsWaiting() ? X51_POLL_READ : 0) | X51_POLL_WRITE;
    case FilePipe: return file->flags & X51_OPEN_WRITE ? pipeReadiness(NULL, file->pipe) : pipeReadiness(file->pipe, NULL);
    case FileTerminal:
        return (terminal->input.count || terminal->endOfFileCount || terminal->isHungUp ? X51_POLL_READ : 0)
            | (!terminal->output || queueSpace(&terminal->output->queue) ? X51_POLL_WRITE : 0) | (terminal->isHungUp ? X51_POLL_HANGUP : 0);
    case FileTerminalController:
        return (terminal->output->queue.count || terminal->holdCount == 1 ? X51_POLL_READ : 0) | X51_POLL_WRITE | (terminal->holdCount == 1 ? X51_POLL_HANGUP : 0);
    case FilePort: return file->port->waitingCount ? X51_POLL_READ : 0;
    case FileConnection: return connectionReadiness(file->connection);
    case FileChannel: return pipeReadiness(file->channel->pipes[file->channelEnd], file->channel->pipes[1 - file->channelEnd]);
    default: return X51_POLL_READ | X51_POLL_WRITE;
    }
}

int seekDescriptor(int32_t descriptor, int32_t offset, uint32_t origin) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (file->kind != FileVolumeNode) return -X51ErrorCannotSeek;
    uint32_t base = origin == X51SeekFromPosition ? file->offset : 0;
    if (origin == X51SeekFromEnd) {
        StrataNodeInformation information;
        lockVolume();
        status = nodeInformation(file->location, &information);
        unlockVolume();
        if (status < 0) return status;
        base = information.size;
    } else if (origin > X51SeekFromEnd) {
        return -X51ErrorInvalid;
    }
    uint32_t position = base + (uint32_t)offset;
    if (position > 0x7FFFFFFF) return -X51ErrorInvalid;
    file->offset = position;
    return (int)position;
}

int resizeFile(int32_t descriptor, uint32_t size) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (file->kind != FileVolumeNode || !(file->flags & X51_OPEN_WRITE)) return -X51ErrorInvalid;
    lockVolume();
    keepBeforeChange(file);
    status = strataResize(volume, file->location.node, size);
    unlockVolume();
    return status;
}

// Puts two descriptors in the program's array, or neither.
static int openTwo(OpenFile *first, OpenFile *second, UserAddress descriptorsAddress) {
    int32_t descriptors[2];
    descriptors[0] = finishOpening(first);
    if (descriptors[0] < 0) { if (second) releaseFile(second); return descriptors[0]; }
    descriptors[1] = finishOpening(second);
    int status = descriptors[1] < 0 ? descriptors[1] : copyToUser(descriptorsAddress, descriptors, sizeof descriptors);
    if (status < 0) {
        closeDescriptor(descriptors[0]);
        if (descriptors[1] >= 0) closeDescriptor(descriptors[1]);
    }
    return status;
}

int openPipe(UserAddress descriptorsAddress) {
    Pipe *pipe;
    OpenFile *reader = createFile(FilePipe, X51_OPEN_READ), *writer = createFile(FilePipe, X51_OPEN_WRITE);
    if (!reader || !writer || createPipe(&pipe) < 0) {
        if (reader) kernelRelease(reader, sizeof *reader);
        if (writer) kernelRelease(writer, sizeof *writer);
        return -X51ErrorOutOfMemory;
    }
    reader->pipe = writer->pipe = pipe;
    return openTwo(reader, writer, descriptorsAddress);
}

// The controller's descriptor first, then the terminal's own.
int openTerminalPair(UserAddress descriptorsAddress) {
    Terminal *terminal;
    OpenFile *controller = createFile(FileTerminalController, X51_OPEN_READ | X51_OPEN_WRITE | X51_OPEN_CLOSE_ON_EXECUTE);
    OpenFile *program = createFile(FileTerminal, X51_OPEN_READ | X51_OPEN_WRITE);
    if (!controller || !program || createTerminal(&terminal) < 0) {
        if (controller) kernelRelease(controller, sizeof *controller);
        if (program) kernelRelease(program, sizeof *program);
        return -X51ErrorOutOfMemory;
    }
    controller->terminal = program->terminal = terminal;
    terminal->holdCount++;
    return openTwo(controller, program, descriptorsAddress);
}

int terminalControl(int32_t descriptor, uint32_t operation, UserAddress argument) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (file->kind != FileTerminal && file->kind != FileTerminalController) return -X51ErrorNotTerminal;
    return controlTerminal(file->terminal, operation, argument);
}

// MARK: - Ports: a name other programs connect to

static int findPort(UserAddress nameAddress, char name[48], Port **result) {
    int status = copyTextFromUser(name, nameAddress, 48);
    if (status < 0) return status;
    if (status == 0) return -X51ErrorInvalid;
    Port *port = allPorts;
    while (port && strcmp(port->name, name) != 0) port = port->next;
    *result = port;
    return 0;
}

int publishPort(UserAddress nameAddress) {
    char name[48];
    Port *port;
    int status = findPort(nameAddress, name, &port);
    if (status < 0) return status;
    if (port) return -X51ErrorExists;
    port = kernelAllocate(sizeof *port);
    OpenFile *file = createFile(FilePort, X51_OPEN_READ | X51_OPEN_CLOSE_ON_EXECUTE);
    if (!port || !file) {
        if (port) kernelRelease(port, sizeof *port);
        if (file) kernelRelease(file, sizeof *file);
        return -X51ErrorOutOfMemory;
    }
    copyText(port->name, name, sizeof port->name);
    port->next = allPorts;
    allPorts = port;
    file->port = port;
    return finishOpening(file);
}

int connectPort(UserAddress nameAddress) {
    char name[48];
    Port *port;
    int status = findPort(nameAddress, name, &port);
    if (status < 0) return status;
    if (!port) return -X51ErrorNotFound;
    if (port->waitingCount == sizeof port->waiting / sizeof port->waiting[0]) return -X51ErrorWouldBlock;
    Channel *channel = kernelAllocate(sizeof *channel);
    OpenFile *file = createFile(FileChannel, X51_OPEN_READ | X51_OPEN_WRITE | X51_OPEN_CLOSE_ON_EXECUTE);
    if (!channel || !file || createPipe(&channel->pipes[0]) < 0) goto failed;
    if (createPipe(&channel->pipes[1]) < 0) {
        closePipeEnd(channel->pipes[0], 0);
        closePipeEnd(channel->pipes[0], 1);
        goto failed;
    }
    channel->endCount = 2;
    file->channel = channel;
    file->channelEnd = 1;
    port->waiting[port->waitingCount++] = channel;
    notifyStream(port);
    return finishOpening(file);
failed:
    if (channel) kernelRelease(channel, sizeof *channel);
    if (file) kernelRelease(file, sizeof *file);
    return -X51ErrorOutOfMemory;
}

int acceptPort(int32_t descriptor, uint32_t flags) {
    OpenFile *portFile;
    int status = fileFromDescriptor(descriptor, &portFile);
    if (status < 0) return status;
    if (portFile->kind != FilePort) return -X51ErrorInvalid;
    Port *port = portFile->port;
    while (port->waitingCount == 0) {
        status = sleepOn(port, 1, 0);
        if (status < 0) return status;
    }
    OpenFile *file = createFile(FileChannel, X51_OPEN_READ | X51_OPEN_WRITE | X51_OPEN_CLOSE_ON_EXECUTE | (flags & X51_OPEN_NONBLOCKING));
    if (!file) return -X51ErrorOutOfMemory;
    file->channel = port->waiting[0];
    file->channelEnd = 0;
    port->waitingCount--;
    memmove(port->waiting, port->waiting + 1, port->waitingCount * sizeof port->waiting[0]);
    return finishOpening(file);
}

int openConnectionFile(uint32_t kind, uint32_t address, uint32_t port, uint32_t flags) {
    OpenFile *file = createFile(FileConnection, X51_OPEN_READ | X51_OPEN_WRITE | X51_OPEN_CLOSE_ON_EXECUTE | (flags & X51_OPEN_NONBLOCKING));
    if (!file) return -X51ErrorOutOfMemory;
    int status = openConnection(kind, address, port, (flags & X51_OPEN_NONBLOCKING) != 0, &file->connection);
    if (status < 0) { kernelRelease(file, sizeof *file); return status; }
    return finishOpening(file);
}

// MARK: - Information

static void describeNode(const StrataNodeInformation *information, StrataView view, struct X51FileInformation *result) {
    memset(result, 0, sizeof *result);
    result->node = information->nodeNumber;
    result->layer = view;
    result->kind = information->mode >> 16;
    result->permissions = information->mode & 07777;
    result->linkCount = information->linkCount;
    result->owner = information->owner;
    result->group = information->group;
    result->size = information->size;
    result->deviceNumber = result->kind == X51KindDevice ? information->parentOrDevice : 0;
    result->createdTime = information->createdTime;
    result->modifiedTime = information->modifiedTime;
    result->changedTime = information->changedTime;
    result->dataBlockCount = information->dataBlockCount;
    result->attributeBytes = information->attributeBytes;
}

int fileInformation(UserAddress pathAddress, UserAddress address, uint32_t followsLinks) {
    FoundPath found;
    struct X51FileInformation result;
    lockVolume();
    int status = findUserPath(pathAddress, followsLinks != 0, &found);
    unlockVolume();
    if (status < 0) return status;
    describeNode(&found.information, found.location.view, &result);
    return copyToUser(address, &result, sizeof result);
}

int descriptorInformation(int32_t descriptor, UserAddress address) {
    OpenFile *file;
    struct X51FileInformation result;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (file->kind == FileVolumeNode) {
        StrataNodeInformation information;
        lockVolume();
        status = nodeInformation(file->location, &information);
        unlockVolume();
        if (status < 0) return status;
        describeNode(&information, file->location.view, &result);
    } else {
        memset(&result, 0, sizeof result);
        result.kind = file->kind == FileDevice ? X51KindDevice : file->kind == FilePipe || file->kind == FileChannel ? X51KindPipe
            : file->kind == FilePort ? X51KindPort : file->kind == FileConnection ? X51KindConnection : X51KindTerminal;
        result.permissions = 0600;
        result.deviceNumber = file->deviceNumber;
    }
    return copyToUser(address, &result, sizeof result);
}

#define PAST_LAYERS_ENTRY 0xFFFFFFFFu

// The next entry from file->offset on: 1, or 0 past the last.
static int nextDirectoryEntry(OpenFile *file, struct X51DirectoryEntry *entry) {
    Location location = file->location;
    memset(entry, 0, sizeof *entry);
    if (location.node == LAYERS_NODE) {
        StrataLayerInformation layer;
        if (strataLayerAt(volume, file->offset, &layer) != 1) return 0;
        file->offset++;
        entry->node = STRATA_ROOT_NODE;
        entry->kind = X51KindDirectory;
        copyText(entry->name, layer.name, sizeof entry->name);
        return 1;
    }
    if (file->offset == PAST_LAYERS_ENTRY) return 0;
    int status = strataNextEntry(volume, location.view, location.node, &file->offset, &entry->node, entry->name);
    if (status == 1) {
        StrataNodeInformation information;
        if (strataNodeInformation(volume, location.view, entry->node, &information) == 0) entry->kind = information.mode >> 16;
    } else if (status == 0 && location.view == 0 && location.node == STRATA_ROOT_NODE) {
        file->offset = PAST_LAYERS_ENTRY;
        entry->node = LAYERS_NODE;
        entry->kind = X51KindDirectory;
        copyText(entry->name, X51_LAYERS_DIRECTORY, sizeof entry->name);
        status = 1;
    }
    return status;
}

int readDirectory(int32_t descriptor, UserAddress address, uint32_t capacity) {
    OpenFile *file;
    int status = fileFromDescriptor(descriptor, &file);
    if (status < 0) return status;
    if (file->kind != FileVolumeNode) return -X51ErrorNotDirectory;
    uint32_t count = 0;
    lockVolume();
    while (count < capacity) {
        struct X51DirectoryEntry entry;
        status = nextDirectoryEntry(file, &entry);
        if (status == 1) status = copyToUser(address + count * sizeof entry, &entry, sizeof entry) < 0 ? -X51ErrorBadAddress : 1;
        if (status != 1) break;
        count++;
    }
    unlockVolume();
    return status < 0 ? status : (int)count;
}

int setWorkingDirectory(UserAddress pathAddress) {
    FoundPath found;
    lockVolume();
    int status = findUserPath(pathAddress, 1, &found);
    if (status == 0 && (found.information.mode & STRATA_KIND_MASK) != STRATA_KIND_DIRECTORY) status = -X51ErrorNotDirectory;
    if (status == 0) status = mayAccess(&found.information, 1);
    if (status == 0) holdNode(found.location);
    unlockVolume();
    if (status < 0) return status;
    Location previous = currentProcess->workingDirectory;
    currentProcess->workingDirectory = found.location;
    releaseNode(previous);
    return 0;
}

int workingDirectory(UserAddress address, uint32_t capacity) {
    char *path = kernelAllocate(X51_LONGEST_PATH), name[STRATA_LONGEST_NAME + 1];
    if (!path) return -X51ErrorOutOfMemory;
    uint32_t start = X51_LONGEST_PATH - 1;  // built from the end
    int status = 0;
    lockVolume();
    Location location = currentProcess->workingDirectory;
    while (status == 0 && (location.view != 0 || location.node != STRATA_ROOT_NODE)) {
        Location parent;
        if (location.node == LAYERS_NODE) {
            copyText(name, X51_LAYERS_DIRECTORY, sizeof name);
            parent = volumeRoot;
        } else if (location.node == STRATA_ROOT_NODE) {
            StrataLayerInformation layer;
            uint32_t index = 0;
            while ((status = strataLayerAt(volume, index++, &layer)) == 1 && layer.view != location.view) {}
            status = status == 1 ? 0 : -X51ErrorNotFound;
            copyText(name, layer.name, sizeof name);
            parent = (Location){ 0, LAYERS_NODE };
        } else {
            status = lookupIn(location, "..", 2, &parent);
            if (status == 0) status = strataNameOfNode(volume, parent.view, parent.node, location.node, name);
        }
        uint32_t length = (uint32_t)strlen(name);
        if (status == 0 && length + 1 > start) status = -X51ErrorNameTooLong;
        if (status < 0) break;
        start -= length;
        memcpy(path + start, name, length);
        path[--start] = '/';
        location = parent;
    }
    unlockVolume();
    if (start == X51_LONGEST_PATH - 1) path[--start] = '/';
    uint32_t length = X51_LONGEST_PATH - 1 - start;
    if (status == 0) status = length + 1 > capacity ? -X51ErrorNameTooLong : copyToUser(address, path + start, length + 1);
    kernelRelease(path, X51_LONGEST_PATH);
    return status < 0 ? status : (int)length;
}

// MARK: - Names

int makeDirectory(UserAddress pathAddress, uint32_t permissions) {
    FoundPath found;
    uint32_t node;
    lockVolume();
    int status = findNewName(pathAddress, &found);
    if (status == 0) status = strataCreate(volume, found.parent.node, found.name, (uint32_t)strlen(found.name), STRATA_KIND_DIRECTORY | (permissions & 0777 & ~CREATION_MASK),
                                           currentProcess->user, currentProcess->group, 0, &node);
    unlockVolume();
    return status;
}

int makeSymbolicLink(UserAddress targetAddress, UserAddress pathAddress) {
    char *target = kernelAllocate(X51_LONGEST_PATH);
    if (!target) return -X51ErrorOutOfMemory;
    FoundPath found;
    uint32_t node;
    int length = copyTextFromUser(target, targetAddress, X51_LONGEST_PATH), status = length < 0 ? length : length == 0 ? -X51ErrorInvalid : 0;
    lockVolume();
    if (status == 0) status = findNewName(pathAddress, &found);
    if (status == 0) status = strataCreate(volume, found.parent.node, found.name, (uint32_t)strlen(found.name), STRATA_KIND_LINK | 0777,
                                           currentProcess->user, currentProcess->group, 0, &node);
    if (status == 0) {
        status = strataWrite(volume, node, 0, target, (uint32_t)length);
        if (status > 0) status = 0;
    }
    unlockVolume();
    kernelRelease(target, X51_LONGEST_PATH);
    return status;
}

int readSymbolicLink(UserAddress pathAddress, UserAddress address, uint32_t capacity) {
    FoundPath found;
    lockVolume();
    int status = findUserPath(pathAddress, 0, &found);
    if (status == 0 && (found.information.mode & STRATA_KIND_MASK) != STRATA_KIND_LINK) status = -X51ErrorInvalid;
    if (status == 0) status = prepareUserMemory(address, capacity, 1);
    if (status == 0) status = strataRead(volume, found.location.view, found.location.node, 0, (void *)address, capacity);
    unlockVolume();
    return status;
}

int removeName(UserAddress pathAddress, uint32_t expectsDirectory) {
    FoundPath found;
    uint32_t nodeToFree;
    lockVolume();
    int status = findUserPath(pathAddress, 0, &found);
    if (status == 0 && found.parent.view == NO_VIEW) status = -X51ErrorNotPermitted;
    if (status == 0 && found.location.node == LAYERS_NODE) status = -X51ErrorNotPermitted;
    if (status == 0) status = mayRemoveFrom(found.parent);
    int isDirectory = status == 0 && (found.information.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY;
    if (status == 0 && isDirectory != (expectsDirectory != 0)) status = isDirectory ? -X51ErrorIsDirectory : -X51ErrorNotDirectory;
    if (status == 0 && !isDirectory) keepVersion(found.parent.node, found.name, found.location.node, StrataKeepFile);
    if (status == 0) status = strataUnlink(volume, found.parent.node, found.name, (uint32_t)strlen(found.name), &nodeToFree);
    if (status == 0) freeOrKeep(nodeToFree);
    unlockVolume();
    return status;
}

int renameFile(UserAddress fromPath, UserAddress toPath) {
    FoundPath from, to;
    uint32_t nodeToFree;
    int replaces = 0;
    lockVolume();
    int status = findUserPath(fromPath, 0, &from);
    if (status == 0 && (from.parent.view == NO_VIEW || from.location.node == LAYERS_NODE)) status = -X51ErrorNotPermitted;
    if (status == 0) status = mayChangeDirectory(from.parent);
    if (status == 0) {
        status = findUserPath(toPath, 0, &to);
        replaces = status == 0;
        if (status == -X51ErrorNotFound && to.parent.view != NO_VIEW) status = 0;
        else if (status == 0 && (to.parent.view == NO_VIEW || to.location.node == LAYERS_NODE)) status = -X51ErrorExists;
    }
    if (status == 0) status = mayChangeDirectory(to.parent);
    if (status == 0 && replaces && to.location.node != from.location.node && (from.information.mode & STRATA_KIND_MASK) != STRATA_KIND_DIRECTORY) {
        keepVersion(to.parent.node, to.name, to.location.node, StrataKeepFile);
    }
    if (status == 0) status = strataRename(volume, from.parent.node, from.name, (uint32_t)strlen(from.name), to.parent.node, to.name, (uint32_t)strlen(to.name), &nodeToFree);
    if (status == 0) freeOrKeep(nodeToFree);
    if (status == 0 && !replaces) strataMoveVersions(volume, from.parent.node, from.name, to.parent.node, to.name);
    unlockVolume();
    return status;
}

int linkFile(UserAddress existingPath, UserAddress newPath) {
    FoundPath existing, added;
    lockVolume();
    int status = findUserPath(existingPath, 0, &existing);
    if (status == 0 && existing.location.view != 0) status = -X51ErrorReadOnly;
    if (status == 0) status = findNewName(newPath, &added);
    if (status == 0) status = strataLink(volume, added.parent.node, added.name, (uint32_t)strlen(added.name), existing.location.node);
    unlockVolume();
    return status;
}

int setFilePermissions(UserAddress pathAddress, uint32_t permissions) {
    FoundPath found;
    lockVolume();
    int status = findToChange(pathAddress, &found);
    if (status == 0 && !isOwner(&found.information)) status = -X51ErrorNotPermitted;
    if (status == 0) status = strataSetPermissions(volume, found.location.node, permissions);
    unlockVolume();
    return status;
}

int setFileOwner(UserAddress pathAddress, uint32_t owner, uint32_t group) {
    FoundPath found;
    if (currentProcess->user != 0) return -X51ErrorNotPermitted;
    lockVolume();
    int status = findToChange(pathAddress, &found);
    if (status == 0) status = strataSetOwner(volume, found.location.node, owner, group);
    unlockVolume();
    return status;
}

int setFileModifiedTime(UserAddress pathAddress, uint32_t modifiedTime) {
    FoundPath found;
    lockVolume();
    int status = findToChange(pathAddress, &found);
    if (status == 0 && !isOwner(&found.information)) status = mayAccess(&found.information, 2);
    if (status == 0) status = strataSetModifiedTime(volume, found.location.node, modifiedTime);
    unlockVolume();
    return status;
}

// MARK: - Attributes

int getFileAttribute(UserAddress pathAddress, UserAddress nameAddress, UserAddress address, uint32_t capacity) {
    FoundPath found;
    char name[STRATA_LONGEST_NAME + 1];
    int status = copyTextFromUser(name, nameAddress, sizeof name);
    if (status < 0) return status;
    if (capacity > STRATA_BLOCK_SIZE) capacity = STRATA_BLOCK_SIZE;
    lockVolume();
    status = findUserPath(pathAddress, 1, &found);
    if (status == 0) status = mayAccess(&found.information, 4);
    if (status == 0) status = prepareUserMemory(address, capacity, 1);
    if (status == 0) status = strataGetAttribute(volume, found.location.view, found.location.node, name, (void *)address, capacity);
    unlockVolume();
    return status;
}

int setFileAttribute(UserAddress pathAddress, UserAddress nameAddress, UserAddress address, uint32_t byteCount) {
    FoundPath found;
    char name[STRATA_LONGEST_NAME + 1];
    int status = copyTextFromUser(name, nameAddress, sizeof name);
    if (status < 0) return status;
    if (byteCount > STRATA_BLOCK_SIZE) return -X51ErrorNoSpace;
    lockVolume();
    status = findToChange(pathAddress, &found);
    if (status == 0) status = mayAccess(&found.information, 2);
    if (status == 0) status = prepareUserMemory(address, byteCount, 0);
    if (status == 0) status = strataSetAttribute(volume, found.location.node, name, (const void *)address, byteCount);
    unlockVolume();
    return status;
}

int removeFileAttribute(UserAddress pathAddress, UserAddress nameAddress) {
    FoundPath found;
    char name[STRATA_LONGEST_NAME + 1];
    int status = copyTextFromUser(name, nameAddress, sizeof name);
    if (status < 0) return status;
    lockVolume();
    status = findToChange(pathAddress, &found);
    if (status == 0) status = mayAccess(&found.information, 2);
    if (status == 0) status = strataRemoveAttribute(volume, found.location.node, name);
    unlockVolume();
    return status;
}

int listFileAttributes(UserAddress pathAddress, UserAddress address, uint32_t capacity) {
    FoundPath found;
    if (capacity > STRATA_BLOCK_SIZE) capacity = STRATA_BLOCK_SIZE;
    lockVolume();
    int status = findUserPath(pathAddress, 1, &found);
    if (status == 0) status = mayAccess(&found.information, 4);
    if (status == 0) status = prepareUserMemory(address, capacity, 1);
    if (status == 0) status = found.location.node == LAYERS_NODE ? 0 : strataListAttributes(volume, found.location.view, found.location.node, (char *)address, capacity);
    unlockVolume();
    return status;
}

// MARK: - The volume

int changeLayer(uint32_t operation, UserAddress nameAddress) {
    char name[STRATA_LONGEST_LAYER_NAME + 1];
    int status = copyTextFromUser(name, nameAddress, sizeof name);
    if (status < 0) return status;
    lockVolume();
    if (operation == X51LayerCreate) {
        status = strataCreateLayer(volume, name);
    } else if (operation == X51LayerDelete) {
        StrataLayerInformation layer;
        uint32_t index = 0;
        while ((status = strataLayerAt(volume, index++, &layer)) == 1 && strcmp(layer.name, name) != 0) {}
        if (status == 0) status = -X51ErrorNotFound;
        else if (status == 1) status = viewHoldCounts[layer.view] ? -X51ErrorBusy : strataDeleteLayer(volume, name);
    } else {
        status = -X51ErrorInvalid;
    }
    unlockVolume();
    return status;
}

int layerAt(uint32_t index, UserAddress address) {
    StrataLayerInformation layer;
    struct X51LayerInformation result;
    lockVolume();
    int status = strataLayerAt(volume, index, &layer);
    unlockVolume();
    if (status != 1) return status;
    memcpy(result.name, layer.name, sizeof result.name);
    result.generation = layer.generation;
    result.createdTime = layer.createdTime;
    status = copyToUser(address, &result, sizeof result);
    return status < 0 ? status : 1;
}

int volumeInformation(UserAddress address) {
    StrataVolumeInformation information;
    struct X51VolumeInformation result;
    strataVolumeInformation(volume, &information);
    memcpy(result.volumeName, information.volumeName, sizeof result.volumeName);
    result.blockSize = STRATA_BLOCK_SIZE;
    result.blockCount = information.blockCount;
    result.freeBlockCount = information.freeBlockCount;
    result.generation = information.generation;
    result.committedTime = information.committedTime;
    result.layerCount = information.layerCount;
    result.changeCount = information.changeCount;
    return copyToUser(address, &result, sizeof result);
}

int synchronize(void) {
    lockVolume();
    int status = strataCommit(volume);
    unlockVolume();
    return status;
}

int verifyVolume(UserAddress address) {
    StrataVerification verification;
    lockVolume();
    int status = strataVerify(volume, &verification);
    unlockVolume();
    _Static_assert(sizeof(StrataVerification) == sizeof(struct X51VolumeVerification), "the same five counts");
    return status < 0 ? status : copyToUser(address, &verification, sizeof verification);
}

// MARK: - Devices of drivers

// The volume is locked. The number of the device with that name, 0: there is none, or an error.
static int findDeviceNode(const char *name, uint32_t *directory) {
    uint32_t node;
    StrataNodeInformation information;
    int status = strataLookup(volume, 0, STRATA_ROOT_NODE, "dev", 3, directory);
    if (status < 0) return status;
    status = strataLookup(volume, 0, *directory, name, (uint32_t)strlen(name), &node);
    if (status == -X51ErrorNotFound) return 0;
    if (status == 0) status = strataNodeInformation(volume, 0, node, &information);
    if (status < 0) return status;
    return (information.mode & STRATA_KIND_MASK) == STRATA_KIND_DEVICE ? (int)information.parentOrDevice : -X51ErrorExists;
}

static int unlinkDevice(uint32_t directory, const char *name) {
    uint32_t nodeToFree;
    int status = strataUnlink(volume, directory, name, (uint32_t)strlen(name), &nodeToFree);
    if (status == 0) freeOrKeep(nodeToFree);
    return status;
}

#ifdef APPLE_SILICON
int volumeIsMounted(void) { return volume != NULL; }
#endif

int addDeviceNode(const char *name, uint32_t deviceNumber, uint32_t permissions) {
    uint32_t directory, node;
    lockVolume();
    int status = findDeviceNode(name, &directory);
    if (status > 0) status = status < X51_FIRST_DRIVER_DEVICE ? -X51ErrorExists : unlinkDevice(directory, name);    // left from an earlier start
    if (status == 0) status = strataCreate(volume, directory, name, (uint32_t)strlen(name), STRATA_KIND_DEVICE | (permissions & 0777), 0, 0, deviceNumber, &node);
    unlockVolume();
    return status;
}

void removeDeviceNode(const char *name, uint32_t deviceNumber) {
    uint32_t directory;
    lockVolume();
    if (findDeviceNode(name, &directory) == (int)deviceNumber) unlinkDevice(directory, name);
    unlockVolume();
}
