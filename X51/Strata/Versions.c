// Older versions of files. What a file in /Home held is kept, before it is written over or
// taken away, as /Versions/Home/.../NAME/2026-12-23 10.41.05: the moment it was saved. Mostly
// its blocks just go there, so keeping them takes no time and no copy.
//
// It is all done with the calls of Strata.h: to the volume a version is a file like any other.
#include "Strata.h"
#include <string.h>

#define DEEPEST_DIRECTORY 32u
#define VERSION_NAME_BYTES 24u              // "2026-12-23 10.41.05", or that and " 2" to " 9"
#define LARGEST_VERSION (16u << 20)
#define LARGEST_COPY (1u << 20)
#define SECONDS_OF_ONE_CHANGE 60u           // changes in place that follow each other so closely are one
#define BLOCKS_TO_KEEP_A_VERSION 64u
#define DROPPED_AT_ONCE (STRATA_NODES_DROPPED_AT_ONCE / 2)

typedef struct { char name[VERSION_NAME_BYTES]; uint32_t node, savedTime; } KnownVersion;

typedef struct {
    KnownVersion versions[STRATA_VERSIONS_PER_FILE];    // oldest first
    uint32_t versionCount;
    uint32_t path[DEEPEST_DIRECTORY];
    uint8_t ours[STRATA_BLOCK_SIZE], theirs[STRATA_BLOCK_SIZE];
} Workspace;

static uint32_t now(StrataVolume *volume) { return strataDevice(volume)->currentTime(strataDevice(volume)->context); }

static int isDirectory(const StrataNodeInformation *information) { return (information->mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY; }

static int isVersionName(const char *name) {
    static const char pattern[] = "0000-00-00 00.00.00 0";
    uint32_t length = (uint32_t)strlen(name);
    if (length != 19 && length != 21) return 0;
    for (uint32_t index = 0; index < length; index++) {
        if (pattern[index] == '0' ? name[index] < '0' || name[index] > '9' : name[index] != pattern[index]) return 0;
    }
    return 1;
}

static void putNumber(char *text, uint32_t digits, uint32_t value) { while (digits--) { text[digits] = (char)('0' + value % 10); value /= 10; } }

static void nameVersion(char name[VERSION_NAME_BYTES], uint32_t seconds) {
    uint32_t days = seconds / 86400 + 719468, era = days / 146097, dayOfEra = days % 146097;
    uint32_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
    uint32_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100), shiftedMonth = (5 * dayOfYear + 2) / 153;
    uint32_t month = shiftedMonth < 10 ? shiftedMonth + 3 : shiftedMonth - 9;
    memcpy(name, "0000-00-00 00.00.00", 20);
    putNumber(name, 4, yearOfEra + era * 400 + (month <= 2));
    putNumber(name + 5, 2, month);
    putNumber(name + 8, 2, dayOfYear - (153 * shiftedMonth + 2) / 5 + 1);
    putNumber(name + 11, 2, seconds / 3600 % 24);
    putNumber(name + 14, 2, seconds / 60 % 60);
    putNumber(name + 17, 2, seconds % 60);
}

// MARK: - Where they are kept

static int look(StrataVolume *volume, uint32_t directory, const char *name, uint32_t *node) {
    return strataLookup(volume, 0, directory, name, (uint32_t)strlen(name), node);
}

// The directory `name` in `parent`, made if `makes`, for the same people as the directory `model`.
static int enterDirectory(StrataVolume *volume, uint32_t parent, const char *name, uint32_t model, int makes, uint32_t *result) {
    StrataNodeInformation information;
    int status = look(volume, parent, name, result);
    if (status == 0) {
        status = strataNodeInformation(volume, 0, *result, &information);
        return status < 0 ? status : isDirectory(&information) ? 0 : -X51ErrorNotDirectory;
    }
    if (status != -X51ErrorNotFound || !makes) return status;
    status = strataNodeInformation(volume, 0, model, &information);
    if (status < 0) return status;
    return strataCreate(volume, parent, name, (uint32_t)strlen(name), STRATA_KIND_DIRECTORY | (information.mode & 0777), information.owner, information.group, 0, result);
}

// Where the versions of the files in `directory` are. -X51ErrorNotFound if they are not kept:
// outside /Home, and wherever a name begins with a dot.
static int findShelf(StrataVolume *volume, uint32_t directory, int makes, Workspace *work, uint32_t *shelf) {
    uint32_t depth = 0;
    char name[STRATA_LONGEST_NAME + 1];
    while (directory != STRATA_ROOT_NODE) {
        StrataNodeInformation information;
        if (depth == DEEPEST_DIRECTORY) return -X51ErrorNotFound;
        work->path[depth++] = directory;
        int status = strataNodeInformation(volume, 0, directory, &information);
        if (status < 0) return status;
        directory = information.parentOrDevice;
    }
    if (depth == 0) return -X51ErrorNotFound;
    // The names are looked at before anything is made.
    for (uint32_t index = depth; index-- > 0;) {
        int status = strataNameOfNode(volume, 0, index + 1 < depth ? work->path[index + 1] : STRATA_ROOT_NODE, work->path[index], name);
        if (status < 0) return status;
        if (name[0] == '.' || (index + 1 == depth && strcmp(name, "Home") != 0)) return -X51ErrorNotFound;
    }
    int status = enterDirectory(volume, STRATA_ROOT_NODE, STRATA_VERSIONS_DIRECTORY, STRATA_ROOT_NODE, makes, shelf);
    for (uint32_t index = depth; index-- > 0 && status == 0;) {
        status = strataNameOfNode(volume, 0, index + 1 < depth ? work->path[index + 1] : STRATA_ROOT_NODE, work->path[index], name);
        if (status == 0) status = enterDirectory(volume, *shelf, name, work->path[index], makes, shelf);
    }
    return status;
}

int strataIsInVersions(StrataVolume *volume, uint32_t directory) {
    uint32_t versions;
    if (look(volume, STRATA_ROOT_NODE, STRATA_VERSIONS_DIRECTORY, &versions) < 0) return 0;
    while (directory != versions) {
        StrataNodeInformation information;
        if (directory == STRATA_ROOT_NODE || strataNodeInformation(volume, 0, directory, &information) < 0) return 0;
        directory = information.parentOrDevice;
    }
    return 1;
}

// MARK: - Keeping

static int listVersions(StrataVolume *volume, uint32_t directory, Workspace *work) {
    uint32_t cursor = 0, node;
    char name[STRATA_LONGEST_NAME + 1];
    int status;
    work->versionCount = 0;
    while ((status = strataNextEntry(volume, 0, directory, &cursor, &node, name)) == 1) {
        StrataNodeInformation information;
        if (!isVersionName(name) || work->versionCount == STRATA_VERSIONS_PER_FILE) continue;
        status = strataNodeInformation(volume, 0, node, &information);
        if (status < 0) return status;
        if (isDirectory(&information)) continue;
        uint32_t place = work->versionCount++;
        for (; place > 0 && strcmp(work->versions[place - 1].name, name) > 0; place--) work->versions[place] = work->versions[place - 1];
        KnownVersion *version = &work->versions[place];
        memcpy(version->name, name, strlen(name) + 1);
        version->node = node;
        version->savedTime = information.modifiedTime;
    }
    return status;
}

static int haveSameContents(StrataVolume *volume, uint32_t node, uint32_t other, uint32_t size, Workspace *work) {
    StrataNodeInformation information;
    if (strataNodeInformation(volume, 0, other, &information) < 0 || information.size != size || size > LARGEST_COPY) return 0;
    for (uint32_t offset = 0; offset < size; offset += STRATA_BLOCK_SIZE) {
        int count = strataRead(volume, 0, node, offset, work->ours, STRATA_BLOCK_SIZE);
        if (count <= 0 || strataRead(volume, 0, other, offset, work->theirs, STRATA_BLOCK_SIZE) != count || memcmp(work->ours, work->theirs, (size_t)count) != 0) return 0;
    }
    return 1;
}

static int copyContents(StrataVolume *volume, uint32_t from, uint32_t to, uint32_t size, Workspace *work) {
    for (uint32_t offset = 0; offset < size; offset += STRATA_BLOCK_SIZE) {
        int count = strataRead(volume, 0, from, offset, work->ours, STRATA_BLOCK_SIZE);
        if (count < 0) return count;
        int written = strataWrite(volume, to, offset, work->ours, (uint32_t)count);
        if (written != count) return written < 0 ? written : -X51ErrorNoSpace;
    }
    return 0;
}

// The version that is missed least: its neighbours are close together for how long ago it was.
// So the recent ones stay dense and the old ones become few. The oldest and the newest stay.
static const KnownVersion *findSuperfluous(const Workspace *work, uint32_t time) {
    const KnownVersion *best = NULL;
    uint64_t bestGap = 0, bestAge = 1;
    for (uint32_t index = 1; index + 1 < work->versionCount; index++) {
        const KnownVersion *version = &work->versions[index];
        uint32_t before = version[-1].savedTime, after = version[1].savedTime;
        uint64_t gap = after > before ? after - before : 0, age = (time > version->savedTime ? time - version->savedTime : 0) + (uint64_t)1;
        if (!best || gap * bestAge < bestGap * age) { best = version; bestGap = gap; bestAge = age; }
    }
    return best;
}

static int keepVersion(StrataVolume *volume, uint32_t directory, const char *name, uint32_t node, StrataKeeping keeping, Workspace *work, uint32_t *nodeToFree) {
    StrataNodeInformation file;
    uint32_t shelf, versions, version, taken;
    int status = strataNodeInformation(volume, 0, node, &file);
    if (status < 0) return status;
    if (name[0] == '.' || (file.mode & STRATA_KIND_MASK) != STRATA_KIND_FILE || file.size == 0 || file.size > LARGEST_VERSION) return 0;
    if (keeping == StrataKeepFile && file.linkCount != 1) return 0;     // it lives on under another name
    if (keeping == StrataKeepCopy && (file.size > LARGEST_COPY || now(volume) - file.modifiedTime < SECONDS_OF_ONE_CHANGE)) return 0;
    status = findShelf(volume, directory, 1, work, &shelf);
    if (status == 0) status = enterDirectory(volume, shelf, name, directory, 1, &versions);
    if (status == 0) status = listVersions(volume, versions, work);
    if (status < 0) return status == -X51ErrorNotFound ? 0 : status;
    if (work->versionCount && haveSameContents(volume, node, work->versions[work->versionCount - 1].node, file.size, work)) return 0;

    char versionName[VERSION_NAME_BYTES];
    nameVersion(versionName, file.modifiedTime);
    for (uint32_t number = 2; (status = look(volume, versions, versionName, &taken)) == 0; number++) {
        if (number > 9) return 0;
        versionName[19] = ' ';
        versionName[20] = (char)('0' + number);
        versionName[21] = 0;
    }
    if (status != -X51ErrorNotFound) return status;
    if (work->versionCount == STRATA_VERSIONS_PER_FILE) {
        const KnownVersion *superfluous = findSuperfluous(work, now(volume));
        status = strataUnlink(volume, versions, superfluous->name, (uint32_t)strlen(superfluous->name), nodeToFree);
        if (status < 0) return status;
    }

    // From here to the caller's own change nothing is committed, so that a crash finds both or neither.
    uint32_t nameLength = (uint32_t)strlen(versionName);
    status = strataPrepareForSeveral(volume, BLOCKS_TO_KEEP_A_VERSION + (keeping == StrataKeepCopy ? file.size / STRATA_BLOCK_SIZE + 1 : 0));
    if (status < 0) return status;
    if (keeping == StrataKeepFile) {
        status = strataLink(volume, versions, versionName, nameLength, node);
        return status < 0 ? status : 1;
    }
    status = strataCreate(volume, versions, versionName, nameLength, file.mode, file.owner, file.group, 0, &version);
    if (status < 0) return status;
    status = keeping == StrataKeepContents ? strataMoveContents(volume, node, version) : copyContents(volume, node, version, file.size, work);
    if (status == 0) status = strataSetModifiedTime(volume, version, file.modifiedTime);
    if (status == 0) return 1;
    uint32_t unfinished = 0;
    if (strataUnlink(volume, versions, versionName, nameLength, &unfinished) == 0 && unfinished) strataFreeNode(volume, unfinished);
    return status;
}

static Workspace *openWorkspace(StrataVolume *volume) { return strataDevice(volume)->allocateMemory(strataDevice(volume)->context, sizeof(Workspace)); }
static void closeWorkspace(StrataVolume *volume, Workspace *work) { strataDevice(volume)->releaseMemory(strataDevice(volume)->context, work, sizeof *work); }

int strataKeepVersion(StrataVolume *volume, uint32_t directory, const char *name, uint32_t node, StrataKeeping keeping, uint32_t *nodeToFree) {
    *nodeToFree = 0;
    Workspace *work = openWorkspace(volume);
    if (!work) return -X51ErrorOutOfMemory;
    int status = keepVersion(volume, directory, name, node, keeping, work, nodeToFree);
    closeWorkspace(volume, work);
    return status;
}

int strataMoveVersions(StrataVolume *volume, uint32_t fromDirectory, const char *fromName, uint32_t toDirectory, const char *toName) {
    uint32_t fromShelf, toShelf, versions, taken, nodeToFree;
    if (fromName[0] == '.' || toName[0] == '.') return 0;
    Workspace *work = openWorkspace(volume);
    if (!work) return -X51ErrorOutOfMemory;
    int status = findShelf(volume, fromDirectory, 0, work, &fromShelf);
    if (status == 0) status = look(volume, fromShelf, fromName, &versions);
    if (status == 0) status = findShelf(volume, toDirectory, 1, work, &toShelf);
    closeWorkspace(volume, work);
    if (status < 0) return status == -X51ErrorNotFound ? 0 : status;
    if (look(volume, toShelf, toName, &taken) == 0) return 0;   // those of a file that had the name before stay
    return strataRename(volume, fromShelf, fromName, (uint32_t)strlen(fromName), toShelf, toName, (uint32_t)strlen(toName), &nodeToFree);
}

// MARK: - Making room

int strataIsShortOfSpace(const StrataVolume *volume) {
    StrataVolumeInformation information;
    strataVolumeInformation(volume, &information);
    return information.freeBlockCount < information.blockCount / 16 || information.freeBlockCount < 2 * LARGEST_COPY / STRATA_BLOCK_SIZE;
}

typedef struct { uint32_t parent, directory, savedTime; char name[VERSION_NAME_BYTES]; } OldVersion;
typedef struct {
    OldVersion found[DROPPED_AT_ONCE];      // oldest first
    uint32_t foundCount;
    struct { uint32_t directory, cursor; } path[DEEPEST_DIRECTORY + 3];
} OldVersions;

static void noteOldVersion(OldVersions *old, const OldVersion *version) {
    uint32_t place = old->foundCount;
    if (place == DROPPED_AT_ONCE && old->found[place - 1].savedTime <= version->savedTime) return;
    if (place == DROPPED_AT_ONCE) place--; else old->foundCount++;
    for (; place > 0 && old->found[place - 1].savedTime > version->savedTime; place--) old->found[place] = old->found[place - 1];
    old->found[place] = *version;
}

static int findOldVersions(StrataVolume *volume, OldVersions *old) {
    // What a layer holds as well takes up its space anyway.
    StrataLayerInformation layer;
    uint32_t newestLayerTime = 0, depth = 1;
    for (uint32_t index = 0; strataLayerAt(volume, index, &layer) == 1; index++) newestLayerTime = layer.createdTime;
    old->foundCount = 0;
    old->path[0].cursor = 0;
    int status = look(volume, STRATA_ROOT_NODE, STRATA_VERSIONS_DIRECTORY, &old->path[0].directory);
    if (status < 0) return status == -X51ErrorNotFound ? 0 : status;
    while (depth) {
        char name[STRATA_LONGEST_NAME + 1];
        uint32_t node, directory = old->path[depth - 1].directory;
        StrataNodeInformation information;
        status = strataNextEntry(volume, 0, directory, &old->path[depth - 1].cursor, &node, name);
        if (status == 0) { depth--; continue; }
        if (status == 1) status = strataNodeInformation(volume, 0, node, &information);
        if (status < 0) return status;
        if (isDirectory(&information)) {
            if (depth == sizeof old->path / sizeof old->path[0]) continue;
            old->path[depth].directory = node;
            old->path[depth++].cursor = 0;
        } else if (depth > 1 && isVersionName(name) && information.changedTime > newestLayerTime) {
            OldVersion version = { .parent = old->path[depth - 2].directory, .directory = directory, .savedTime = information.modifiedTime };
            memcpy(version.name, name, strlen(name) + 1);
            noteOldVersion(old, &version);
        }
    }
    return 0;
}

int strataDropOldVersions(StrataVolume *volume, uint32_t nodesToFree[STRATA_NODES_DROPPED_AT_ONCE]) {
    const StrataDevice *device = strataDevice(volume);
    OldVersions *old = device->allocateMemory(device->context, sizeof *old);
    if (!old) return -X51ErrorOutOfMemory;
    int count = 0, status = findOldVersions(volume, old);
    for (uint32_t index = 0; index < old->foundCount && status == 0; index++) {
        const OldVersion *version = &old->found[index];
        char name[STRATA_LONGEST_NAME + 1];
        uint32_t node;
        status = strataUnlink(volume, version->directory, version->name, (uint32_t)strlen(version->name), &node);
        if (status == 0 && node) nodesToFree[count++] = node;
        // With its last version the file's directory goes as well.
        if (status == 0 && strataNameOfNode(volume, 0, version->parent, version->directory, name) == 0
            && strataUnlink(volume, version->parent, name, (uint32_t)strlen(name), &node) == 0 && node) nodesToFree[count++] = node;
    }
    device->releaseMemory(device->context, old, sizeof *old);
    return count ? count : status;
}
