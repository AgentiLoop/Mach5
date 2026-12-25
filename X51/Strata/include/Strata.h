// The Strata volume code. The X51 kernel and the host tools compile the same source.
//
// Calls return 0 or a count, or a negated X51Error. The caller makes sure only one call runs
// at a time on a volume; a device callback may sleep.
#ifndef STRATA_H
#define STRATA_H

#include <stddef.h>
#include <stdint.h>
#include "StrataFormat.h"
#include "X51Errors.h"

typedef struct StrataDevice {
    void *context;
    uint32_t blockCount;
    int (*readBlocks)(void *context, uint32_t firstBlock, uint32_t blockCount, void *memory);
    int (*writeBlocks)(void *context, uint32_t firstBlock, uint32_t blockCount, const void *memory);
    int (*flush)(void *context);
    uint32_t (*currentTime)(void *context);
    void *(*allocateMemory)(void *context, size_t byteCount);   // block-aligned
    void (*releaseMemory)(void *context, void *memory, size_t byteCount);
} StrataDevice;

typedef struct StrataVolume StrataVolume;

// Which tree a node is looked up in: 0 is the volume as it is now, n is layer slot n - 1.
typedef uint32_t StrataView;

typedef struct StrataNodeInformation {
    uint32_t nodeNumber, mode, linkCount, owner, group, size;
    uint32_t createdTime, modifiedTime, changedTime;
    uint32_t parentOrDevice, dataBlockCount, attributeBytes;
} StrataNodeInformation;

typedef struct StrataVolumeInformation {
    char volumeName[64];
    uint32_t blockCount, freeBlockCount, generation, committedTime, layerCount;
    uint32_t changeCount;       // moves with every change to the volume since it was mounted
} StrataVolumeInformation;

typedef struct StrataLayerInformation {
    char name[STRATA_LONGEST_LAYER_NAME + 1];
    uint32_t generation, createdTime;
    StrataView view;
} StrataLayerInformation;

typedef struct StrataVerification {
    uint32_t nodesChecked, blocksChecked, damagedBlocks, wrongLinkCounts, badDirectoryEntries;
} StrataVerification;

int strataFormat(const StrataDevice *device, const char *volumeName);
// A volume on a device that has become larger than it was grows to the device's size.
int strataMount(const StrataDevice *device, uint32_t cacheBlockCount, StrataVolume **volume);
int strataUnmount(StrataVolume *volume);
int strataCommit(StrataVolume *volume);
int strataHasUncommittedChanges(const StrataVolume *volume);
void strataVolumeInformation(const StrataVolume *volume, StrataVolumeInformation *information);

int strataNodeInformation(StrataVolume *volume, StrataView view, uint32_t node, StrataNodeInformation *information);
int strataLookup(StrataVolume *volume, StrataView view, uint32_t directory, const char *name, uint32_t nameLength, uint32_t *node);
int strataCreate(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength,
                 uint32_t mode, uint32_t owner, uint32_t group, uint32_t deviceNumber, uint32_t *node);
int strataLink(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength, uint32_t node);
// Takes the name away. If that was the last link *nodeToFree is the node, else 0; the
// caller then calls strataFreeNode once nothing has the file open.
int strataUnlink(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength, uint32_t *nodeToFree);
int strataFreeNode(StrataVolume *volume, uint32_t node);
int strataRename(StrataVolume *volume, uint32_t fromDirectory, const char *fromName, uint32_t fromLength,
                 uint32_t toDirectory, const char *toName, uint32_t toLength, uint32_t *nodeToFree);
// Reads entries from position `*cursor` on; 1 with an entry, 0 at the end.
int strataNextEntry(StrataVolume *volume, StrataView view, uint32_t directory, uint32_t *cursor,
                    uint32_t *node, char name[STRATA_LONGEST_NAME + 1]);
// The name `node` has in `directory`.
int strataNameOfNode(StrataVolume *volume, StrataView view, uint32_t directory, uint32_t node, char name[STRATA_LONGEST_NAME + 1]);

int strataRead(StrataVolume *volume, StrataView view, uint32_t node, uint32_t offset, void *memory, uint32_t byteCount);
int strataWrite(StrataVolume *volume, uint32_t node, uint32_t offset, const void *memory, uint32_t byteCount);
int strataResize(StrataVolume *volume, uint32_t node, uint32_t size);
int strataSetPermissions(StrataVolume *volume, uint32_t node, uint32_t permissions);
int strataSetOwner(StrataVolume *volume, uint32_t node, uint32_t owner, uint32_t group);
int strataSetModifiedTime(StrataVolume *volume, uint32_t node, uint32_t modifiedTime);

int strataGetAttribute(StrataVolume *volume, StrataView view, uint32_t node, const char *name, void *value, uint32_t capacity);
int strataSetAttribute(StrataVolume *volume, uint32_t node, const char *name, const void *value, uint32_t byteCount);
int strataRemoveAttribute(StrataVolume *volume, uint32_t node, const char *name);
// The names, each ended by a zero byte.
int strataListAttributes(StrataVolume *volume, StrataView view, uint32_t node, char *names, uint32_t capacity);

int strataCreateLayer(StrataVolume *volume, const char *name);
int strataDeleteLayer(StrataVolume *volume, const char *name);
// Layer number `index` of those there are, oldest first; 1, or 0 past the last.
int strataLayerAt(StrataVolume *volume, uint32_t index, StrataLayerInformation *information);

// MARK: Older versions of the files in /Home (Versions.c)
//
// strataKeepVersion is called before a file is written over, replaced or taken away, and keeps
// what it holds. 1, or 0 when there is no need: it is empty, the same as the newest version, or
// nowhere versions are kept. Of too many versions one goes, which the caller frees: *nodeToFree.

typedef enum {
    StrataKeepContents,     // the file is about to be emptied: its blocks go to the version
    StrataKeepFile,         // its name is about to go: the file itself gets a name as a version
    StrataKeepCopy          // it is about to be changed in place
} StrataKeeping;

int strataKeepVersion(StrataVolume *volume, uint32_t directory, const char *name, uint32_t node, StrataKeeping keeping, uint32_t *nodeToFree);
// After a renaming the versions go along, those of everything in a directory too.
int strataMoveVersions(StrataVolume *volume, uint32_t fromDirectory, const char *fromName, uint32_t toDirectory, const char *toName);
int strataIsInVersions(StrataVolume *volume, uint32_t directory);
// While the volume is short of space the oldest versions go, a few with each call; how many
// nodes the caller has to free.
#define STRATA_NODES_DROPPED_AT_ONCE 16u
int strataIsShortOfSpace(const StrataVolume *volume);
int strataDropOldVersions(StrataVolume *volume, uint32_t nodesToFree[STRATA_NODES_DROPPED_AT_ONCE]);

// What they are made with.
const StrataDevice *strataDevice(const StrataVolume *volume);
// Changes that copy no more blocks than that are committed together after this.
int strataPrepareForSeveral(StrataVolume *volume, uint32_t blockCount);
// Gives the contents of one file to an empty one, block by block without copying them.
int strataMoveContents(StrataVolume *volume, uint32_t fromNode, uint32_t toNode);

// Reads every block of every tree against its checksum and counts every link.
int strataVerify(StrataVolume *volume, StrataVerification *result);

#endif
