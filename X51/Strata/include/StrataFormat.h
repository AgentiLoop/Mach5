// Strata, the X51 file system: how a volume looks on disk.
//
// A volume is a tree of 4096-byte blocks and nothing in the tree is ever overwritten. A
// change writes new copies of the blocks it touches, up to the root; the volume moves to the
// new tree in one step when a volume header naming it is written. A crash at any moment
// leaves the last complete tree. Keeping an old root keeps that whole state of the volume:
// that is a layer.
//
//   block 0, block 1   volume headers, written in turn; the valid one with the higher
//                      generation is the volume
//   everything else    pointer blocks, node blocks, file data and attributes
//
// Every pointer carries the checksum of the block it names, so a damaged block is found
// when it is read. Which blocks are free is not recorded: it follows from the trees and is
// worked out when the volume is mounted.
//
// All numbers are big-endian 32-bit words.
#ifndef STRATA_FORMAT_H
#define STRATA_FORMAT_H

#include <stdint.h>

#define STRATA_BLOCK_SIZE 4096u
#define STRATA_MAGIC 0x53545241u          // 'STRA'
#define STRATA_VERSION 1u
#define STRATA_HEADER_COUNT 2u
#define STRATA_POINTERS_PER_BLOCK 256u
#define STRATA_NODES_PER_BLOCK 16u
#define STRATA_ENTRIES_PER_BLOCK 32u
#define STRATA_INLINE_BYTES 160u
#define STRATA_LONGEST_NAME 115u
#define STRATA_ROOT_NODE 1u
#define STRATA_MAXIMUM_LAYERS 10u
#define STRATA_LONGEST_LAYER_NAME 47u
#define STRATA_DEEPEST_TREE 4u
#define STRATA_VERSIONS_DIRECTORY "Versions"
#define STRATA_VERSIONS_PER_FILE 32u

typedef struct { uint32_t stored; } DiskWord;

static inline uint32_t diskGet(DiskWord word) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(word.stored);
#else
    return word.stored;
#endif
}
static inline void diskSet(DiskWord *word, uint32_t value) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    word->stored = __builtin_bswap32(value);
#else
    word->stored = value;
#endif
}

typedef struct {
    DiskWord blockNumber;       // 0: nothing here (a hole in a file reads as zeros)
    DiskWord birthGeneration;   // the generation that wrote the block
    DiskWord checksum;
    DiskWord unused;
} StrataPointer;                // 16 bytes

// The mode word: the kind in the high half, Unix permission bits in the low.
#define STRATA_KIND_MASK        0xFFFF0000u
#define STRATA_KIND_FILE        0x00010000u
#define STRATA_KIND_DIRECTORY   0x00020000u
#define STRATA_KIND_LINK        0x00030000u
#define STRATA_KIND_DEVICE      0x00040000u

typedef struct {
    DiskWord mode;              // 0: this node is free
    DiskWord linkCount;
    DiskWord owner, group;
    DiskWord size;              // bytes; for a directory, always whole blocks
    DiskWord createdTime, modifiedTime, changedTime;
    DiskWord treeDepth;         // levels of pointer blocks between dataRoot and the data
    DiskWord isInline;          // 1: the contents are inlineData and dataRoot is empty
    DiskWord parentOrDevice;    // a directory's parent node; a device's number
    DiskWord attributeBytes;
    DiskWord dataBlockCount;
    DiskWord unused[3];
    StrataPointer dataRoot;
    StrataPointer attributeRoot;
    uint8_t inlineData[STRATA_INLINE_BYTES];
} StrataNode;                   // 256 bytes

typedef struct {
    DiskWord nodeNumber;        // 0: this entry is free
    DiskWord nameHash;
    DiskWord nameLength;
    char name[STRATA_LONGEST_NAME + 1];
} StrataDirectoryEntry;         // 128 bytes

typedef struct {
    char name[STRATA_LONGEST_LAYER_NAME + 1];
    DiskWord generation;        // 0: no layer here
    DiskWord createdTime;
    StrataNode nodeTable;
} StrataLayer;                  // 312 bytes

typedef struct {
    DiskWord magic, version, blockCount, generation, committedTime;
    DiskWord checksum;          // of the whole block with this word 0
    DiskWord unused[2];
    char volumeName[64];
    StrataNode nodeTable;       // the file holding every node, 16 to a block
    StrataLayer layers[STRATA_MAXIMUM_LAYERS];
    uint8_t padding[STRATA_BLOCK_SIZE - 32 - 64 - 256 - 312 * STRATA_MAXIMUM_LAYERS];
} StrataHeader;                 // 4096 bytes

_Static_assert(sizeof(StrataPointer) == 16, "pointer layout");
_Static_assert(sizeof(StrataNode) == 256, "node layout");
_Static_assert(sizeof(StrataDirectoryEntry) == 128, "directory entry layout");
_Static_assert(sizeof(StrataHeader) == STRATA_BLOCK_SIZE, "header layout");

// Two running sums over the block's words. The second depends on their order.
static inline uint32_t strataChecksum(const void *block) {
    const DiskWord *words = (const DiskWord *)block;
    uint32_t sum = 0x58353101u, orderedSum = 0;
    for (uint32_t index = 0; index < STRATA_BLOCK_SIZE / 4; index += 4) {
        sum += diskGet(words[index]);     orderedSum += sum;
        sum += diskGet(words[index + 1]); orderedSum += sum;
        sum += diskGet(words[index + 2]); orderedSum += sum;
        sum += diskGet(words[index + 3]); orderedSum += sum;
    }
    return sum ^ (orderedSum << 13 | orderedSum >> 19);
}

static inline uint32_t strataNameHash(const char *name, uint32_t length) {
    uint32_t hash = 0x9E3779B9u;
    for (uint32_t index = 0; index < length; index++) hash = (hash ^ (uint8_t)name[index]) * 0x01000193u;
    return hash;
}

#endif
