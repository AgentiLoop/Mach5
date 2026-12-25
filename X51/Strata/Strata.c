#include "Strata.h"
#include <string.h>

typedef struct CachedBlock {
    uint32_t blockNumber;             // 0: nothing cached here
    uint32_t holdCount;
    int isDirty;
    struct CachedBlock *nextInBucket;
    struct CachedBlock *newer, *older; // by last use
    uint8_t *contents;
} CachedBlock;

struct StrataVolume {
    StrataDevice device;
    StrataHeader *header;             // the volume as it is now, changes included
    uint32_t currentGeneration;       // what the next commit will be
    uint32_t newestLayerGeneration;
    int hasChanges;
    uint32_t changeCount;

    uint32_t *usedBlocks;             // one bit per block
    uint32_t *releasedBlocks;         // free once the next commit is on disk
    uint32_t bitmapBytes;
    uint32_t freeBlockCount, releasedBlockCount;
    uint32_t allocationCursor;
    uint32_t nodeSearchStart;

    CachedBlock *cachedBlocks;
    uint8_t *cacheContents;
    CachedBlock **buckets;
    uint32_t cacheBlockCount, bucketCount, dirtyBlockCount;
    CachedBlock *newestBlock, *oldestBlock;
};

// Blocks kept back so that removing files always works on a full volume.
#define RESERVED_BLOCKS 64u

typedef enum { TreeHoldsData, TreeHoldsNodes } TreeContents;

// MARK: - Block cache

static uint32_t bucketFor(const StrataVolume *volume, uint32_t blockNumber) {
    return (blockNumber * 0x9E3779B1u) & (volume->bucketCount - 1);
}

static void removeFromUseList(StrataVolume *volume, CachedBlock *block) {
    if (block->newer) block->newer->older = block->older; else volume->newestBlock = block->older;
    if (block->older) block->older->newer = block->newer; else volume->oldestBlock = block->newer;
    block->newer = block->older = NULL;
}

static void addAsNewest(StrataVolume *volume, CachedBlock *block) {
    block->newer = NULL;
    block->older = volume->newestBlock;
    if (volume->newestBlock) volume->newestBlock->newer = block; else volume->oldestBlock = block;
    volume->newestBlock = block;
}

static void addAsOldest(StrataVolume *volume, CachedBlock *block) {
    block->older = NULL;
    block->newer = volume->oldestBlock;
    if (volume->oldestBlock) volume->oldestBlock->older = block; else volume->newestBlock = block;
    volume->oldestBlock = block;
}

static CachedBlock *findCachedBlock(StrataVolume *volume, uint32_t blockNumber) {
    CachedBlock *block = volume->buckets[bucketFor(volume, blockNumber)];
    while (block && block->blockNumber != blockNumber) block = block->nextInBucket;
    return block;
}

static void forgetCachedBlock(StrataVolume *volume, CachedBlock *block) {
    CachedBlock **link = &volume->buckets[bucketFor(volume, block->blockNumber)];
    while (*link != block) link = &(*link)->nextInBucket;
    *link = block->nextInBucket;
    block->nextInBucket = NULL;
    block->blockNumber = 0;
    if (block->isDirty) { block->isDirty = 0; volume->dirtyBlockCount--; }
}

// A cache slot for `blockNumber`, held, its contents undefined.
static CachedBlock *claimCachedBlock(StrataVolume *volume, uint32_t blockNumber) {
    CachedBlock *block = volume->oldestBlock;
    while (block && (block->holdCount || block->isDirty)) block = block->newer;
    if (!block) return NULL;
    if (block->blockNumber) forgetCachedBlock(volume, block);
    block->blockNumber = blockNumber;
    block->holdCount = 1;
    uint32_t bucket = bucketFor(volume, blockNumber);
    block->nextInBucket = volume->buckets[bucket];
    volume->buckets[bucket] = block;
    removeFromUseList(volume, block);
    addAsNewest(volume, block);
    return block;
}

static void releaseBlock(CachedBlock *block) { if (block) block->holdCount--; }

static void markDirty(StrataVolume *volume, CachedBlock *block) {
    if (!block->isDirty) { block->isDirty = 1; volume->dirtyBlockCount++; }
}

// The block `pointer` names, held; its checksum is checked when it comes from the device.
static int readPointer(StrataVolume *volume, const StrataPointer *pointer, CachedBlock **result) {
    uint32_t blockNumber = diskGet(pointer->blockNumber);
    if (blockNumber < STRATA_HEADER_COUNT || blockNumber >= volume->device.blockCount) return -X51ErrorDamaged;
    CachedBlock *block = findCachedBlock(volume, blockNumber);
    if (block) {
        block->holdCount++;
        removeFromUseList(volume, block);
        addAsNewest(volume, block);
        *result = block;
        return 0;
    }
    block = claimCachedBlock(volume, blockNumber);
    if (!block) return -X51ErrorOutOfMemory;
    int status = volume->device.readBlocks(volume->device.context, blockNumber, 1, block->contents);
    if (status == 0 && strataChecksum(block->contents) != diskGet(pointer->checksum)) status = -X51ErrorDamaged;
    if (status < 0) {
        block->holdCount = 0;
        forgetCachedBlock(volume, block);
        removeFromUseList(volume, block);
        addAsOldest(volume, block);
        return status;
    }
    *result = block;
    return 0;
}

// MARK: - Free space

static int bitIsSet(const uint32_t *bitmap, uint32_t bit) { return bitmap[bit >> 5] >> (bit & 31) & 1; }
static void setBit(uint32_t *bitmap, uint32_t bit) { bitmap[bit >> 5] |= 1u << (bit & 31); }
static void clearBit(uint32_t *bitmap, uint32_t bit) { bitmap[bit >> 5] &= ~(1u << (bit & 31)); }

static uint32_t allocateBlock(StrataVolume *volume) {
    uint32_t blockCount = volume->device.blockCount;
    if (volume->freeBlockCount == 0) return 0;
    uint32_t candidate = volume->allocationCursor;
    for (uint32_t examined = 0; examined < blockCount + 32;) {
        if (candidate >= blockCount) candidate = STRATA_HEADER_COUNT;
        if ((candidate & 31) == 0 && volume->usedBlocks[candidate >> 5] == 0xFFFFFFFFu) { candidate += 32; examined += 32; continue; }
        if (!bitIsSet(volume->usedBlocks, candidate)) {
            setBit(volume->usedBlocks, candidate);
            volume->freeBlockCount--;
            volume->allocationCursor = candidate + 1;
            return candidate;
        }
        candidate++; examined++;
    }
    return 0;
}

// The tree that is being changed no longer uses the block `pointer` names.
static void releasePointer(StrataVolume *volume, StrataPointer *pointer) {
    uint32_t blockNumber = diskGet(pointer->blockNumber), birth = diskGet(pointer->birthGeneration);
    memset(pointer, 0, sizeof *pointer);
    if (blockNumber == 0) return;
    if (birth == volume->currentGeneration) {
        // Written since the last commit: nothing on disk names it.
        CachedBlock *block = findCachedBlock(volume, blockNumber);
        if (block) {
            forgetCachedBlock(volume, block);
            removeFromUseList(volume, block);
            addAsOldest(volume, block);
        }
        clearBit(volume->usedBlocks, blockNumber);
        volume->freeBlockCount++;
    } else if (birth > volume->newestLayerGeneration) {
        if (!bitIsSet(volume->releasedBlocks, blockNumber)) {
            setBit(volume->releasedBlocks, blockNumber);
            volume->releasedBlockCount++;
        }
    } // else a layer still holds it
}

static int hasSpaceFor(const StrataVolume *volume, uint32_t blockCount) {
    return volume->freeBlockCount >= blockCount + RESERVED_BLOCKS;
}

// MARK: - Block trees

// The block `pointer` names, held and ready to be changed: a new copy unless it is already
// one of this generation's. The memory `pointer` lies in must itself be ready to be changed.
static int writePointer(StrataVolume *volume, StrataPointer *pointer, CachedBlock **result) {
    uint32_t oldBlockNumber = diskGet(pointer->blockNumber);
    if (oldBlockNumber && diskGet(pointer->birthGeneration) == volume->currentGeneration) return readPointer(volume, pointer, result);
    CachedBlock *oldBlock = NULL;
    if (oldBlockNumber) {
        int status = readPointer(volume, pointer, &oldBlock);
        if (status < 0) return status;
    }
    uint32_t newBlockNumber = allocateBlock(volume);
    if (!newBlockNumber) { releaseBlock(oldBlock); return -X51ErrorNoSpace; }
    // A clean copy of what was there before the block was freed may still be cached.
    CachedBlock *stale = findCachedBlock(volume, newBlockNumber);
    if (stale) forgetCachedBlock(volume, stale);
    CachedBlock *newBlock = claimCachedBlock(volume, newBlockNumber);
    if (!newBlock) {
        clearBit(volume->usedBlocks, newBlockNumber);
        volume->freeBlockCount++;
        releaseBlock(oldBlock);
        return -X51ErrorOutOfMemory;
    }
    if (oldBlock) memcpy(newBlock->contents, oldBlock->contents, STRATA_BLOCK_SIZE);
    else memset(newBlock->contents, 0, STRATA_BLOCK_SIZE);
    releaseBlock(oldBlock);
    releasePointer(volume, pointer);
    diskSet(&pointer->blockNumber, newBlockNumber);
    diskSet(&pointer->birthGeneration, volume->currentGeneration);
    markDirty(volume, newBlock);
    *result = newBlock;
    return 0;
}

static uint32_t treeCapacity(uint32_t depth) {
    return depth >= STRATA_DEEPEST_TREE ? 0xFFFFFFFFu : 1u << (8 * depth);
}

static uint32_t slotAtLevel(uint32_t fileBlock, uint32_t level) { return fileBlock >> (8 * (level - 1)) & 255; }

// Block `fileBlock` of the node's contents, held, or NULL in *result for a hole.
static int readTreeBlock(StrataVolume *volume, const StrataNode *node, uint32_t fileBlock, CachedBlock **result) {
    uint32_t depth = diskGet(node->treeDepth);
    *result = NULL;
    if (depth > STRATA_DEEPEST_TREE) return -X51ErrorDamaged;
    if (fileBlock >= treeCapacity(depth)) return 0;
    StrataPointer pointer = node->dataRoot;
    for (uint32_t level = depth; ; level--) {
        if (diskGet(pointer.blockNumber) == 0) return 0;
        CachedBlock *block;
        int status = readPointer(volume, &pointer, &block);
        if (status < 0) return status;
        if (level == 0) { *result = block; return 0; }
        pointer = ((StrataPointer *)block->contents)[slotAtLevel(fileBlock, level)];
        releaseBlock(block);
    }
}

// The same block ready to be changed, made if it was a hole. `node` must be changeable.
static int writeTreeBlock(StrataVolume *volume, StrataNode *node, uint32_t fileBlock, CachedBlock **result) {
    uint32_t depth = diskGet(node->treeDepth);
    if (depth > STRATA_DEEPEST_TREE) return -X51ErrorDamaged;
    while (fileBlock >= treeCapacity(depth)) {
        // Another level: a new root whose first pointer is the old one.
        if (diskGet(node->dataRoot.blockNumber)) {
            StrataPointer oldRoot = node->dataRoot, newRoot;
            memset(&newRoot, 0, sizeof newRoot);
            CachedBlock *rootBlock;
            int status = writePointer(volume, &newRoot, &rootBlock);
            if (status < 0) return status;
            ((StrataPointer *)rootBlock->contents)[0] = oldRoot;
            releaseBlock(rootBlock);
            node->dataRoot = newRoot;
        }
        diskSet(&node->treeDepth, ++depth);
    }
    StrataPointer *pointer = &node->dataRoot;
    CachedBlock *parent = NULL;
    for (uint32_t level = depth; ; level--) {
        CachedBlock *block;
        int isNew = diskGet(pointer->blockNumber) == 0;
        int status = writePointer(volume, pointer, &block);
        releaseBlock(parent);
        if (status < 0) return status;
        if (level == 0) {
            if (isNew) diskSet(&node->dataBlockCount, diskGet(node->dataBlockCount) + 1);
            *result = block;
            return 0;
        }
        parent = block;
        pointer = &((StrataPointer *)block->contents)[slotAtLevel(fileBlock, level)];
    }
}

// Gives up every block from file block `keptBlocks` on below `pointer`, whose subtree
// starts at file block `firstBlock`. Counts data blocks given up.
static int trimSubtree(StrataVolume *volume, StrataPointer *pointer, uint32_t level, uint32_t firstBlock,
                       uint32_t keptBlocks, uint32_t *releasedCount) {
    if (diskGet(pointer->blockNumber) == 0) return 0;
    if (level == 0) {
        if (firstBlock >= keptBlocks) { releasePointer(volume, pointer); (*releasedCount)++; }
        return 0;
    }
    uint32_t blocksPerChild = treeCapacity(level - 1);
    int removesAll = firstBlock >= keptBlocks;
    CachedBlock *block;
    int status = removesAll ? readPointer(volume, pointer, &block) : writePointer(volume, pointer, &block);
    if (status < 0) return status;
    for (uint32_t slot = 0; slot < STRATA_POINTERS_PER_BLOCK && status == 0; slot++) {
        uint32_t childFirst = firstBlock + slot * blocksPerChild;
        if (childFirst + (blocksPerChild - 1) < keptBlocks) continue;
        StrataPointer *child = &((StrataPointer *)block->contents)[slot];
        if (removesAll) {
            // This pointer block goes too: leave its cached copy as it is on disk.
            StrataPointer copy = *child;
            status = trimSubtree(volume, &copy, level - 1, childFirst, keptBlocks, releasedCount);
        } else {
            status = trimSubtree(volume, child, level - 1, childFirst, keptBlocks, releasedCount);
        }
    }
    releaseBlock(block);
    if (status == 0 && removesAll) releasePointer(volume, pointer);
    return status;
}

static int trimTree(StrataVolume *volume, StrataNode *node, uint32_t keptBlocks) {
    uint32_t releasedCount = 0;
    int status = trimSubtree(volume, &node->dataRoot, diskGet(node->treeDepth), 0, keptBlocks, &releasedCount);
    diskSet(&node->dataBlockCount, diskGet(node->dataBlockCount) - releasedCount);
    if (status == 0 && keptBlocks == 0) { memset(&node->dataRoot, 0, sizeof node->dataRoot); diskSet(&node->treeDepth, 0); }
    return status;
}

// MARK: - Nodes

static const StrataNode *nodeTableFor(const StrataVolume *volume, StrataView view) {
    if (view == 0) return &volume->header->nodeTable;
    if (view > STRATA_MAXIMUM_LAYERS || diskGet(volume->header->layers[view - 1].generation) == 0) return NULL;
    return &volume->header->layers[view - 1].nodeTable;
}

// Node `nodeNumber` where it lies in the cache; `holder` keeps it there until released.
static int readNode(StrataVolume *volume, StrataView view, uint32_t nodeNumber, const StrataNode **node, CachedBlock **holder) {
    const StrataNode *table = nodeTableFor(volume, view);
    if (!table || nodeNumber == 0) return -X51ErrorNotFound;
    int status = readTreeBlock(volume, table, nodeNumber / STRATA_NODES_PER_BLOCK, holder);
    if (status < 0) return status;
    if (!*holder) return -X51ErrorNotFound;
    *node = &((const StrataNode *)(*holder)->contents)[nodeNumber % STRATA_NODES_PER_BLOCK];
    if (diskGet((*node)->mode) == 0) { releaseBlock(*holder); return -X51ErrorNotFound; }
    return 0;
}

static void noteChange(StrataVolume *volume) { volume->hasChanges = 1; volume->changeCount++; }

static int writeNode(StrataVolume *volume, uint32_t nodeNumber, StrataNode **node, CachedBlock **holder) {
    if (nodeNumber == 0) return -X51ErrorNotFound;
    int status = writeTreeBlock(volume, &volume->header->nodeTable, nodeNumber / STRATA_NODES_PER_BLOCK, holder);
    if (status < 0) return status;
    noteChange(volume);
    *node = &((StrataNode *)(*holder)->contents)[nodeNumber % STRATA_NODES_PER_BLOCK];
    return 0;
}

static uint32_t currentTime(StrataVolume *volume) { return volume->device.currentTime(volume->device.context); }

static uint32_t kindOf(const StrataNode *node) { return diskGet(node->mode) & STRATA_KIND_MASK; }

static int allocateNode(StrataVolume *volume, uint32_t *nodeNumber) {
    StrataNode *table = &volume->header->nodeTable;
    uint32_t tableNodes = diskGet(table->size) / sizeof(StrataNode);
    uint32_t candidate = volume->nodeSearchStart;
    while (candidate < tableNodes) {
        CachedBlock *block;
        int status = readTreeBlock(volume, table, candidate / STRATA_NODES_PER_BLOCK, &block);
        if (status < 0) return status;
        if (!block) break;
        const StrataNode *nodes = (const StrataNode *)block->contents;
        do {
            if (candidate != 0 && diskGet(nodes[candidate % STRATA_NODES_PER_BLOCK].mode) == 0) {
                releaseBlock(block);
                *nodeNumber = candidate;
                volume->nodeSearchStart = candidate + 1;
                return 0;
            }
            candidate++;
        } while (candidate % STRATA_NODES_PER_BLOCK);
        releaseBlock(block);
    }
    CachedBlock *block;
    uint32_t newBlock = tableNodes / STRATA_NODES_PER_BLOCK;
    int status = writeTreeBlock(volume, table, newBlock, &block);
    if (status < 0) return status;
    releaseBlock(block);
    diskSet(&table->size, (newBlock + 1) * STRATA_BLOCK_SIZE);
    *nodeNumber = newBlock * STRATA_NODES_PER_BLOCK + (newBlock == 0 ? 1 : 0);
    volume->nodeSearchStart = *nodeNumber + 1;
    return 0;
}

// MARK: - Commit

static int sealPointer(StrataVolume *volume, StrataPointer *pointer, uint32_t level, TreeContents contents);

static int sealNode(StrataVolume *volume, StrataNode *node) {
    if (diskGet(node->mode) == 0) return 0;
    int status = sealPointer(volume, &node->dataRoot, diskGet(node->treeDepth), TreeHoldsData);
    return status < 0 ? status : sealPointer(volume, &node->attributeRoot, 0, TreeHoldsData);
}

// Writes the changed blocks below `pointer`, deepest first, filling in their checksums.
static int sealPointer(StrataVolume *volume, StrataPointer *pointer, uint32_t level, TreeContents contents) {
    uint32_t blockNumber = diskGet(pointer->blockNumber);
    if (blockNumber == 0 || diskGet(pointer->birthGeneration) != volume->currentGeneration) return 0;
    CachedBlock *block = findCachedBlock(volume, blockNumber);
    if (!block) return -X51ErrorDamaged;
    int status = 0;
    if (level > 0) {
        StrataPointer *children = (StrataPointer *)block->contents;
        for (uint32_t slot = 0; slot < STRATA_POINTERS_PER_BLOCK && status == 0; slot++) status = sealPointer(volume, &children[slot], level - 1, contents);
    } else if (contents == TreeHoldsNodes) {
        StrataNode *nodes = (StrataNode *)block->contents;
        for (uint32_t slot = 0; slot < STRATA_NODES_PER_BLOCK && status == 0; slot++) status = sealNode(volume, &nodes[slot]);
    }
    if (status < 0) return status;
    diskSet(&pointer->checksum, strataChecksum(block->contents));
    return volume->device.writeBlocks(volume->device.context, blockNumber, 1, block->contents);
}

static int writeHeader(StrataVolume *volume) {
    StrataHeader *header = volume->header;
    diskSet(&header->generation, volume->currentGeneration);
    diskSet(&header->committedTime, currentTime(volume));
    diskSet(&header->checksum, 0);
    diskSet(&header->checksum, strataChecksum(header));
    return volume->device.writeBlocks(volume->device.context, volume->currentGeneration % STRATA_HEADER_COUNT, 1, header);
}

static void updateNewestLayer(StrataVolume *volume) {
    volume->newestLayerGeneration = 0;
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS; slot++) {
        uint32_t generation = diskGet(volume->header->layers[slot].generation);
        if (generation > volume->newestLayerGeneration) volume->newestLayerGeneration = generation;
    }
}

static int commitKeepingLayer(StrataVolume *volume, StrataLayer *layerToFill) {
    if (!volume->hasChanges) return 0;
    StrataDevice *device = &volume->device;
    StrataNode *table = &volume->header->nodeTable;
    int status = sealPointer(volume, &table->dataRoot, diskGet(table->treeDepth), TreeHoldsNodes);
    if (status == 0) status = device->flush(device->context);
    if (status < 0) return status;
    if (layerToFill) {
        layerToFill->nodeTable = *table;
        diskSet(&layerToFill->generation, volume->currentGeneration);
        diskSet(&layerToFill->createdTime, currentTime(volume));
    }
    status = writeHeader(volume);
    if (status == 0) status = device->flush(device->context);
    if (status < 0) return status;

    // The new tree is the volume. What only the old one used is free.
    for (uint32_t index = 0; index < volume->cacheBlockCount; index++) volume->cachedBlocks[index].isDirty = 0;
    volume->dirtyBlockCount = 0;
    if (volume->releasedBlockCount) {
        for (uint32_t word = 0; word < volume->bitmapBytes / 4; word++) {
            volume->usedBlocks[word] &= ~volume->releasedBlocks[word];
            volume->releasedBlocks[word] = 0;
        }
        volume->freeBlockCount += volume->releasedBlockCount;
        volume->releasedBlockCount = 0;
    }
    volume->currentGeneration++;
    volume->hasChanges = 0;
    updateNewestLayer(volume);
    return 0;
}

int strataCommit(StrataVolume *volume) { return commitKeepingLayer(volume, NULL); }
int strataHasUncommittedChanges(const StrataVolume *volume) { return volume->hasChanges; }

// Called before every change: commits what there is when the cache is filling with changed
// blocks, or when only a commit will free enough space. Never in the middle of a change.
static int prepareToChange(StrataVolume *volume, uint32_t blocksNeeded) {
    if (volume->dirtyBlockCount > volume->cacheBlockCount / 2
        || (!hasSpaceFor(volume, blocksNeeded) && volume->releasedBlockCount)) {
        int status = strataCommit(volume);
        if (status < 0) return status;
    }
    return 0;
}

// The blocks one small change can copy: the path to a node, to a directory block and back.
#define BLOCKS_PER_SMALL_CHANGE 24u

static int prepareToAdd(StrataVolume *volume, uint32_t blocksNeeded) {
    int status = prepareToChange(volume, blocksNeeded + BLOCKS_PER_SMALL_CHANGE);
    if (status < 0) return status;
    return hasSpaceFor(volume, blocksNeeded + BLOCKS_PER_SMALL_CHANGE) ? 0 : -X51ErrorNoSpace;
}

const StrataDevice *strataDevice(const StrataVolume *volume) { return &volume->device; }

int strataPrepareForSeveral(StrataVolume *volume, uint32_t blockCount) {
    if (volume->dirtyBlockCount + blockCount > volume->cacheBlockCount / 2) {
        int status = strataCommit(volume);
        if (status < 0) return status;
    }
    return prepareToAdd(volume, blockCount);
}

// MARK: - Walking the trees

typedef struct {
    StrataVolume *volume;
    StrataVerification *verification;  // NULL when only marking
} TreeWalk;

static int walkPointer(TreeWalk *walk, const StrataPointer *pointer, uint32_t level, TreeContents contents) {
    StrataVolume *volume = walk->volume;
    uint32_t blockNumber = diskGet(pointer->blockNumber);
    if (blockNumber == 0) return 0;
    if (blockNumber < STRATA_HEADER_COUNT || blockNumber >= volume->device.blockCount) {
        if (!walk->verification) return -X51ErrorDamaged;
        walk->verification->damagedBlocks++;
        return 0;
    }
    if (!walk->verification) {
        // A block met before stands for a whole subtree met before.
        if (bitIsSet(volume->usedBlocks, blockNumber)) return 0;
        setBit(volume->usedBlocks, blockNumber);
        volume->freeBlockCount--;
        if (level == 0 && contents == TreeHoldsData) return 0;
    }
    CachedBlock *block;
    int status = readPointer(volume, pointer, &block);
    if (walk->verification) walk->verification->blocksChecked++;
    if (status < 0) {
        if (walk->verification && status == -X51ErrorDamaged) { walk->verification->damagedBlocks++; return 0; }
        return status;
    }
    if (level > 0) {
        const StrataPointer *children = (const StrataPointer *)block->contents;
        for (uint32_t slot = 0; slot < STRATA_POINTERS_PER_BLOCK && status == 0; slot++) status = walkPointer(walk, &children[slot], level - 1, contents);
    } else if (contents == TreeHoldsNodes) {
        const StrataNode *nodes = (const StrataNode *)block->contents;
        for (uint32_t slot = 0; slot < STRATA_NODES_PER_BLOCK && status == 0; slot++) {
            if (diskGet(nodes[slot].mode) == 0) continue;
            if (walk->verification) walk->verification->nodesChecked++;
            status = walkPointer(walk, &nodes[slot].dataRoot, diskGet(nodes[slot].treeDepth), TreeHoldsData);
            if (status == 0) status = walkPointer(walk, &nodes[slot].attributeRoot, 0, TreeHoldsData);
        }
    }
    releaseBlock(block);
    return status;
}

static int walkNodeTable(TreeWalk *walk, const StrataNode *table) {
    return walkPointer(walk, &table->dataRoot, diskGet(table->treeDepth), TreeHoldsNodes);
}

// Works out which blocks are in use from the live tree and every layer.
static int rebuildFreeSpace(StrataVolume *volume) {
    memset(volume->usedBlocks, 0, volume->bitmapBytes);
    memset(volume->releasedBlocks, 0, volume->bitmapBytes);
    volume->releasedBlockCount = 0;
    volume->freeBlockCount = volume->device.blockCount - STRATA_HEADER_COUNT;
    for (uint32_t block = 0; block < STRATA_HEADER_COUNT; block++) setBit(volume->usedBlocks, block);
    TreeWalk walk = { volume, NULL };
    int status = walkNodeTable(&walk, &volume->header->nodeTable);
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS && status == 0; slot++) {
        if (diskGet(volume->header->layers[slot].generation)) status = walkNodeTable(&walk, &volume->header->layers[slot].nodeTable);
    }
    return status;
}

// MARK: - Format, mount, unmount

static void copyName(char *destination, const char *source, uint32_t capacity) {
    uint32_t length = 0;
    while (length < capacity - 1 && source[length]) { destination[length] = source[length]; length++; }
    memset(destination + length, 0, capacity - length);
}

int strataFormat(const StrataDevice *device, const char *volumeName) {
    if (device->blockCount < 256) return -X51ErrorNoSpace;
    uint8_t *memory = device->allocateMemory(device->context, STRATA_BLOCK_SIZE * 2);
    if (!memory) return -X51ErrorOutOfMemory;
    memset(memory, 0, STRATA_BLOCK_SIZE * 2);
    StrataHeader *header = (StrataHeader *)memory;
    StrataNode *nodes = (StrataNode *)(memory + STRATA_BLOCK_SIZE);
    uint32_t now = device->currentTime(device->context);

    StrataNode *root = &nodes[STRATA_ROOT_NODE];
    diskSet(&root->mode, STRATA_KIND_DIRECTORY | 0755);
    diskSet(&root->linkCount, 1);
    diskSet(&root->createdTime, now); diskSet(&root->modifiedTime, now); diskSet(&root->changedTime, now);
    diskSet(&root->parentOrDevice, STRATA_ROOT_NODE);

    diskSet(&header->magic, STRATA_MAGIC);
    diskSet(&header->version, STRATA_VERSION);
    diskSet(&header->blockCount, device->blockCount);
    diskSet(&header->generation, 1);
    diskSet(&header->committedTime, now);
    copyName(header->volumeName, volumeName, sizeof header->volumeName);
    StrataNode *table = &header->nodeTable;
    diskSet(&table->mode, STRATA_KIND_FILE);
    diskSet(&table->linkCount, 1);
    diskSet(&table->size, STRATA_BLOCK_SIZE);
    diskSet(&table->dataBlockCount, 1);
    diskSet(&table->dataRoot.blockNumber, STRATA_HEADER_COUNT);
    diskSet(&table->dataRoot.birthGeneration, 1);
    diskSet(&table->dataRoot.checksum, strataChecksum(nodes));
    int status = device->writeBlocks(device->context, STRATA_HEADER_COUNT, 1, nodes);
    // The other header must not be left over from an older volume.
    memset(nodes, 0, STRATA_BLOCK_SIZE);
    if (status == 0) status = device->writeBlocks(device->context, 0, 1, nodes);
    diskSet(&header->checksum, strataChecksum(header));
    if (status == 0) status = device->writeBlocks(device->context, 1, 1, header);
    if (status == 0) status = device->flush(device->context);
    device->releaseMemory(device->context, memory, STRATA_BLOCK_SIZE * 2);
    return status;
}

static int headerIsValid(StrataHeader *header, uint32_t deviceBlocks) {
    if (diskGet(header->magic) != STRATA_MAGIC || diskGet(header->version) != STRATA_VERSION) return 0;
    if (diskGet(header->blockCount) > deviceBlocks) return 0;
    uint32_t recorded = diskGet(header->checksum);
    diskSet(&header->checksum, 0);
    uint32_t computed = strataChecksum(header);
    diskSet(&header->checksum, recorded);
    return recorded == computed;
}

static void *allocateCleared(const StrataDevice *device, size_t byteCount) {
    void *memory = device->allocateMemory(device->context, byteCount);
    if (memory) memset(memory, 0, byteCount);
    return memory;
}

static void releaseVolume(StrataVolume *volume) {
    StrataDevice device = volume->device;
    if (volume->header) device.releaseMemory(device.context, volume->header, STRATA_BLOCK_SIZE);
    if (volume->usedBlocks) device.releaseMemory(device.context, volume->usedBlocks, volume->bitmapBytes);
    if (volume->releasedBlocks) device.releaseMemory(device.context, volume->releasedBlocks, volume->bitmapBytes);
    if (volume->cachedBlocks) device.releaseMemory(device.context, volume->cachedBlocks, volume->cacheBlockCount * sizeof(CachedBlock));
    if (volume->cacheContents) device.releaseMemory(device.context, volume->cacheContents, (size_t)volume->cacheBlockCount * STRATA_BLOCK_SIZE);
    if (volume->buckets) device.releaseMemory(device.context, volume->buckets, volume->bucketCount * sizeof(CachedBlock *));
    device.releaseMemory(device.context, volume, sizeof *volume);
}

// Files that were open but had no name left when the volume was last used.
static int freeOrphans(StrataVolume *volume) {
    uint32_t nodeCount = diskGet(volume->header->nodeTable.size) / sizeof(StrataNode);
    for (uint32_t number = 1; number < nodeCount; number++) {
        const StrataNode *node; CachedBlock *holder;
        int status = readNode(volume, 0, number, &node, &holder);
        if (status == -X51ErrorNotFound) continue;
        if (status < 0) return status;
        int isOrphan = diskGet(node->linkCount) == 0;
        releaseBlock(holder);
        if (isOrphan) { status = strataFreeNode(volume, number); if (status < 0) return status; }
    }
    return 0;
}

int strataMount(const StrataDevice *device, uint32_t cacheBlockCount, StrataVolume **result) {
    StrataVolume *volume = allocateCleared(device, sizeof *volume);
    if (!volume) return -X51ErrorOutOfMemory;
    volume->device = *device;
    volume->cacheBlockCount = cacheBlockCount;
    volume->bucketCount = 64;
    while (volume->bucketCount < cacheBlockCount) volume->bucketCount <<= 1;
    volume->bitmapBytes = (device->blockCount / 32 + 1) * 4;
    volume->header = allocateCleared(device, STRATA_BLOCK_SIZE);
    volume->usedBlocks = allocateCleared(device, volume->bitmapBytes);
    volume->releasedBlocks = allocateCleared(device, volume->bitmapBytes);
    volume->cachedBlocks = allocateCleared(device, cacheBlockCount * sizeof(CachedBlock));
    volume->cacheContents = device->allocateMemory(device->context, (size_t)cacheBlockCount * STRATA_BLOCK_SIZE);
    volume->buckets = allocateCleared(device, volume->bucketCount * sizeof(CachedBlock *));
    int status = -X51ErrorOutOfMemory;
    if (!volume->header || !volume->usedBlocks || !volume->releasedBlocks || !volume->cachedBlocks || !volume->cacheContents || !volume->buckets) goto failed;
    for (uint32_t index = 0; index < cacheBlockCount; index++) {
        volume->cachedBlocks[index].contents = volume->cacheContents + (size_t)index * STRATA_BLOCK_SIZE;
        addAsNewest(volume, &volume->cachedBlocks[index]);
    }

    uint32_t bestGeneration = 0;
    StrataHeader *candidate = (StrataHeader *)volume->cacheContents;
    for (uint32_t block = 0; block < STRATA_HEADER_COUNT; block++) {
        status = device->readBlocks(device->context, block, 1, candidate);
        if (status < 0) goto failed;
        if (headerIsValid(candidate, device->blockCount) && diskGet(candidate->generation) > bestGeneration) {
            bestGeneration = diskGet(candidate->generation);
            *volume->header = *candidate;
        }
    }
    status = -X51ErrorDamaged;
    if (bestGeneration == 0) goto failed;
    if (diskGet(volume->header->blockCount) < device->blockCount) {     // it has become larger: the next commit takes all of it
        diskSet(&volume->header->blockCount, device->blockCount);
        volume->hasChanges = 1;
    }
    volume->currentGeneration = bestGeneration + 1;
    volume->allocationCursor = STRATA_HEADER_COUNT;
    volume->nodeSearchStart = 1;
    updateNewestLayer(volume);
    status = rebuildFreeSpace(volume);
    if (status == 0) status = freeOrphans(volume);
    if (status < 0) goto failed;
    *result = volume;
    return 0;
failed:
    releaseVolume(volume);
    return status;
}

int strataUnmount(StrataVolume *volume) {
    int status = strataCommit(volume);
    releaseVolume(volume);
    return status;
}

void strataVolumeInformation(const StrataVolume *volume, StrataVolumeInformation *information) {
    memcpy(information->volumeName, volume->header->volumeName, sizeof information->volumeName);
    information->blockCount = volume->device.blockCount;
    information->freeBlockCount = volume->freeBlockCount + volume->releasedBlockCount;
    information->generation = volume->currentGeneration - 1;
    information->committedTime = diskGet(volume->header->committedTime);
    information->changeCount = volume->changeCount;
    information->layerCount = 0;
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS; slot++) information->layerCount += diskGet(volume->header->layers[slot].generation) != 0;
}

// MARK: - Contents

static int readContents(StrataVolume *volume, const StrataNode *node, uint32_t offset, uint8_t *memory, uint32_t byteCount) {
    uint32_t size = diskGet(node->size);
    if (offset >= size) return 0;
    if (byteCount > size - offset) byteCount = size - offset;
    if (diskGet(node->isInline)) {
        if (size > STRATA_INLINE_BYTES) return -X51ErrorDamaged;
        memcpy(memory, node->inlineData + offset, byteCount);
        return (int)byteCount;
    }
    uint32_t copied = 0;
    while (copied < byteCount) {
        uint32_t within = (offset + copied) % STRATA_BLOCK_SIZE, portion = STRATA_BLOCK_SIZE - within;
        if (portion > byteCount - copied) portion = byteCount - copied;
        CachedBlock *block;
        int status = readTreeBlock(volume, node, (offset + copied) / STRATA_BLOCK_SIZE, &block);
        if (status < 0) return copied ? (int)copied : status;
        if (block) memcpy(memory + copied, block->contents + within, portion);
        else memset(memory + copied, 0, portion);
        releaseBlock(block);
        copied += portion;
    }
    return (int)copied;
}

// Moves inline contents out to a block of their own.
static int makeRoomOutside(StrataVolume *volume, StrataNode *node) {
    if (!diskGet(node->isInline)) return 0;
    uint32_t size = diskGet(node->size);
    if (size) {
        CachedBlock *block;
        diskSet(&node->isInline, 0);
        int status = writeTreeBlock(volume, node, 0, &block);
        if (status < 0) { diskSet(&node->isInline, 1); return status; }
        memcpy(block->contents, node->inlineData, size);
        releaseBlock(block);
    }
    diskSet(&node->isInline, 0);
    memset(node->inlineData, 0, sizeof node->inlineData);
    return 0;
}

static int writeContents(StrataVolume *volume, StrataNode *node, uint32_t offset, const uint8_t *memory, uint32_t byteCount) {
    uint32_t size = diskGet(node->size), end = offset + byteCount;
    if (end < offset || end > 0x7FFFFFFFu) return -X51ErrorFileTooLarge;
    if (size == 0 && diskGet(node->dataRoot.blockNumber) == 0) diskSet(&node->isInline, 1);
    if (diskGet(node->isInline) && end <= STRATA_INLINE_BYTES) {
        memcpy(node->inlineData + offset, memory, byteCount);
        if (end > size) diskSet(&node->size, end);
        return (int)byteCount;
    }
    int status = makeRoomOutside(volume, node);
    if (status < 0) return status;
    uint32_t copied = 0;
    while (copied < byteCount) {
        uint32_t within = (offset + copied) % STRATA_BLOCK_SIZE, portion = STRATA_BLOCK_SIZE - within;
        if (portion > byteCount - copied) portion = byteCount - copied;
        CachedBlock *block;
        status = hasSpaceFor(volume, STRATA_DEEPEST_TREE + 2)
            ? writeTreeBlock(volume, node, (offset + copied) / STRATA_BLOCK_SIZE, &block) : -X51ErrorNoSpace;
        if (status < 0) break;
        memcpy(block->contents + within, memory + copied, portion);
        releaseBlock(block);
        copied += portion;
    }
    if (offset + copied > size && copied) diskSet(&node->size, offset + copied);
    return copied ? (int)copied : status;
}

int strataRead(StrataVolume *volume, StrataView view, uint32_t nodeNumber, uint32_t offset, void *memory, uint32_t byteCount) {
    const StrataNode *node; CachedBlock *holder;
    int status = readNode(volume, view, nodeNumber, &node, &holder);
    if (status < 0) return status;
    status = readContents(volume, node, offset, memory, byteCount);
    releaseBlock(holder);
    return status;
}

int strataWrite(StrataVolume *volume, uint32_t nodeNumber, uint32_t offset, const void *memory, uint32_t byteCount) {
    const uint32_t largestStep = 64 * 1024;
    uint32_t written = 0;
    if (byteCount == 0) return 0;
    while (written < byteCount) {
        uint32_t portion = byteCount - written < largestStep ? byteCount - written : largestStep;
        int status = prepareToAdd(volume, 1);
        StrataNode *node; CachedBlock *holder;
        if (status == 0) status = writeNode(volume, nodeNumber, &node, &holder);
        if (status < 0) return written ? (int)written : status;
        status = writeContents(volume, node, offset + written, (const uint8_t *)memory + written, portion);
        uint32_t now = currentTime(volume);
        diskSet(&node->modifiedTime, now); diskSet(&node->changedTime, now);
        releaseBlock(holder);
        if (status < 0) return written ? (int)written : status;
        written += (uint32_t)status;
        if ((uint32_t)status < portion) break;
    }
    return (int)written;
}

static int resizeNode(StrataVolume *volume, StrataNode *node, uint32_t size) {
    uint32_t oldSize = diskGet(node->size);
    if (size > 0x7FFFFFFFu) return -X51ErrorFileTooLarge;
    int status = 0;
    if (diskGet(node->isInline)) {
        if (size > STRATA_INLINE_BYTES) status = makeRoomOutside(volume, node);
        else if (size < oldSize) memset(node->inlineData + size, 0, oldSize - size);
    } else if (size < oldSize) {
        status = trimTree(volume, node, (size + STRATA_BLOCK_SIZE - 1) / STRATA_BLOCK_SIZE);
        // Growing the file again must find zeros past the end.
        uint32_t within = size % STRATA_BLOCK_SIZE;
        if (status == 0 && within) {
            CachedBlock *block;
            status = readTreeBlock(volume, node, size / STRATA_BLOCK_SIZE, &block);
            if (status == 0 && block) {
                releaseBlock(block);
                status = writeTreeBlock(volume, node, size / STRATA_BLOCK_SIZE, &block);
                if (status == 0) { memset(block->contents + within, 0, STRATA_BLOCK_SIZE - within); releaseBlock(block); }
            }
        }
    }
    if (status == 0) diskSet(&node->size, size);
    return status;
}

int strataResize(StrataVolume *volume, uint32_t nodeNumber, uint32_t size) {
    StrataNode *node; CachedBlock *holder;
    int status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE);
    if (status == 0) status = writeNode(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    status = resizeNode(volume, node, size);
    uint32_t now = currentTime(volume);
    diskSet(&node->modifiedTime, now); diskSet(&node->changedTime, now);
    releaseBlock(holder);
    return status;
}

int strataMoveContents(StrataVolume *volume, uint32_t fromNode, uint32_t toNode) {
    StrataNode *from, *to; CachedBlock *fromHolder, *toHolder;
    int status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE);
    if (status == 0) status = writeNode(volume, fromNode, &from, &fromHolder);
    if (status < 0) return status;
    status = writeNode(volume, toNode, &to, &toHolder);
    if (status < 0) { releaseBlock(fromHolder); return status; }
    if (from == to || diskGet(to->size) || diskGet(to->dataRoot.blockNumber)) {
        status = -X51ErrorInvalid;
    } else {
        uint32_t now = currentTime(volume);
        to->size = from->size;
        to->treeDepth = from->treeDepth;
        to->isInline = from->isInline;
        to->dataBlockCount = from->dataBlockCount;
        to->dataRoot = from->dataRoot;
        memcpy(to->inlineData, from->inlineData, sizeof to->inlineData);
        diskSet(&from->size, 0); diskSet(&from->treeDepth, 0); diskSet(&from->isInline, 0); diskSet(&from->dataBlockCount, 0);
        memset(&from->dataRoot, 0, sizeof from->dataRoot);
        memset(from->inlineData, 0, sizeof from->inlineData);
        diskSet(&from->modifiedTime, now); diskSet(&from->changedTime, now); diskSet(&to->changedTime, now);
    }
    releaseBlock(toHolder);
    releaseBlock(fromHolder);
    return status;
}

int strataFreeNode(StrataVolume *volume, uint32_t nodeNumber) {
    StrataNode *node; CachedBlock *holder;
    int status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE);
    if (status == 0) status = writeNode(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    status = trimTree(volume, node, 0);
    releasePointer(volume, &node->attributeRoot);
    if (status == 0) {
        memset(node, 0, sizeof *node);
        if (nodeNumber < volume->nodeSearchStart) volume->nodeSearchStart = nodeNumber;
    }
    releaseBlock(holder);
    return status;
}

// MARK: - Directories

typedef struct { uint32_t nodeNumber, entryIndex; } FoundEntry;

// Looks `name` up; *freeEntry, if asked for, is the first entry a new name can go in.
static int findEntry(StrataVolume *volume, StrataView view, uint32_t directory, const char *name, uint32_t nameLength,
                     FoundEntry *found, uint32_t *freeEntry) {
    const StrataNode *node; CachedBlock *holder;
    int status = readNode(volume, view, directory, &node, &holder);
    if (status < 0) return status;
    if (kindOf(node) != STRATA_KIND_DIRECTORY) { releaseBlock(holder); return -X51ErrorNotDirectory; }
    uint32_t blockCount = diskGet(node->size) / STRATA_BLOCK_SIZE, hash = strataNameHash(name, nameLength);
    int hasFreeEntry = 0;
    status = -X51ErrorNotFound;
    for (uint32_t blockIndex = 0; blockIndex < blockCount; blockIndex++) {
        CachedBlock *block;
        int readStatus = readTreeBlock(volume, node, blockIndex, &block);
        if (readStatus < 0) { status = readStatus; break; }
        if (!block) continue;
        const StrataDirectoryEntry *entries = (const StrataDirectoryEntry *)block->contents;
        for (uint32_t slot = 0; slot < STRATA_ENTRIES_PER_BLOCK; slot++) {
            uint32_t entryNode = diskGet(entries[slot].nodeNumber);
            if (entryNode == 0) {
                if (!hasFreeEntry && freeEntry) { *freeEntry = blockIndex * STRATA_ENTRIES_PER_BLOCK + slot; hasFreeEntry = 1; }
            } else if (diskGet(entries[slot].nameHash) == hash && diskGet(entries[slot].nameLength) == nameLength
                       && memcmp(entries[slot].name, name, nameLength) == 0) {
                found->nodeNumber = entryNode;
                found->entryIndex = blockIndex * STRATA_ENTRIES_PER_BLOCK + slot;
                status = 0;
                break;
            }
        }
        releaseBlock(block);
        if (status == 0) break;
    }
    if (!hasFreeEntry && freeEntry) *freeEntry = blockCount * STRATA_ENTRIES_PER_BLOCK;
    releaseBlock(holder);
    return status;
}

static int nameIsUsable(const char *name, uint32_t nameLength) {
    if (nameLength == 0) return -X51ErrorInvalid;
    if (nameLength > STRATA_LONGEST_NAME) return -X51ErrorNameTooLong;
    if ((nameLength == 1 && name[0] == '.') || (nameLength == 2 && name[0] == '.' && name[1] == '.')) return -X51ErrorExists;
    for (uint32_t index = 0; index < nameLength; index++) if (name[index] == '/' || name[index] == 0) return -X51ErrorInvalid;
    return 0;
}

// Puts a name (or, with node 0, nothing) in entry `entryIndex` of a directory.
static int setEntry(StrataVolume *volume, uint32_t directory, uint32_t entryIndex, uint32_t nodeNumber, const char *name, uint32_t nameLength) {
    StrataNode *node; CachedBlock *holder, *block;
    int status = writeNode(volume, directory, &node, &holder);
    if (status < 0) return status;
    uint32_t blockIndex = entryIndex / STRATA_ENTRIES_PER_BLOCK;
    status = writeTreeBlock(volume, node, blockIndex, &block);
    if (status == 0) {
        StrataDirectoryEntry *entry = &((StrataDirectoryEntry *)block->contents)[entryIndex % STRATA_ENTRIES_PER_BLOCK];
        memset(entry, 0, sizeof *entry);
        if (nodeNumber) {
            diskSet(&entry->nodeNumber, nodeNumber);
            diskSet(&entry->nameHash, strataNameHash(name, nameLength));
            diskSet(&entry->nameLength, nameLength);
            memcpy(entry->name, name, nameLength);
        }
        releaseBlock(block);
        if ((blockIndex + 1) * STRATA_BLOCK_SIZE > diskGet(node->size)) diskSet(&node->size, (blockIndex + 1) * STRATA_BLOCK_SIZE);
        uint32_t now = currentTime(volume);
        diskSet(&node->modifiedTime, now); diskSet(&node->changedTime, now);
    }
    releaseBlock(holder);
    return status;
}

int strataLookup(StrataVolume *volume, StrataView view, uint32_t directory, const char *name, uint32_t nameLength, uint32_t *result) {
    if (nameLength == 1 && name[0] == '.') { *result = directory; return 0; }
    if (nameLength == 2 && name[0] == '.' && name[1] == '.') {
        StrataNodeInformation information;
        int status = strataNodeInformation(volume, view, directory, &information);
        if (status < 0) return status;
        if ((information.mode & STRATA_KIND_MASK) != STRATA_KIND_DIRECTORY) return -X51ErrorNotDirectory;
        *result = information.parentOrDevice;
        return 0;
    }
    if (nameLength > STRATA_LONGEST_NAME) return -X51ErrorNameTooLong;
    FoundEntry found;
    int status = findEntry(volume, view, directory, name, nameLength, &found, NULL);
    if (status == 0) *result = found.nodeNumber;
    return status;
}

int strataCreate(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength,
                 uint32_t mode, uint32_t owner, uint32_t group, uint32_t deviceNumber, uint32_t *result) {
    int status = nameIsUsable(name, nameLength);
    if (status == 0) status = prepareToAdd(volume, 2);
    if (status < 0) return status;
    FoundEntry found; uint32_t freeEntry, nodeNumber;
    status = findEntry(volume, 0, directory, name, nameLength, &found, &freeEntry);
    if (status == 0) return -X51ErrorExists;
    if (status != -X51ErrorNotFound) return status;
    StrataNodeInformation directoryInformation;
    status = strataNodeInformation(volume, 0, directory, &directoryInformation);
    if (status == 0 && directoryInformation.linkCount == 0) status = -X51ErrorNotFound;
    if (status == 0) status = allocateNode(volume, &nodeNumber);
    StrataNode *node; CachedBlock *holder;
    if (status == 0) status = writeNode(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    uint32_t now = currentTime(volume);
    memset(node, 0, sizeof *node);
    diskSet(&node->mode, mode);
    diskSet(&node->linkCount, 1);
    diskSet(&node->owner, owner); diskSet(&node->group, group);
    diskSet(&node->createdTime, now); diskSet(&node->modifiedTime, now); diskSet(&node->changedTime, now);
    diskSet(&node->parentOrDevice, (mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY ? directory : deviceNumber);
    releaseBlock(holder);
    status = setEntry(volume, directory, freeEntry, nodeNumber, name, nameLength);
    if (status < 0) { strataFreeNode(volume, nodeNumber); return status; }
    *result = nodeNumber;
    return 0;
}

static int changeLinkCount(StrataVolume *volume, uint32_t nodeNumber, int difference, uint32_t *newCount) {
    StrataNode *node; CachedBlock *holder;
    int status = writeNode(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    uint32_t count = diskGet(node->linkCount) + (uint32_t)difference;
    diskSet(&node->linkCount, count);
    diskSet(&node->changedTime, currentTime(volume));
    if (newCount) *newCount = count;
    releaseBlock(holder);
    return 0;
}

int strataLink(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength, uint32_t nodeNumber) {
    StrataNodeInformation information;
    int status = nameIsUsable(name, nameLength);
    if (status == 0) status = strataNodeInformation(volume, 0, nodeNumber, &information);
    if (status < 0) return status;
    if ((information.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY) return -X51ErrorIsDirectory;
    status = prepareToAdd(volume, 1);
    if (status < 0) return status;
    FoundEntry found; uint32_t freeEntry;
    status = findEntry(volume, 0, directory, name, nameLength, &found, &freeEntry);
    if (status == 0) return -X51ErrorExists;
    if (status != -X51ErrorNotFound) return status;
    status = changeLinkCount(volume, nodeNumber, 1, NULL);
    if (status == 0) status = setEntry(volume, directory, freeEntry, nodeNumber, name, nameLength);
    return status;
}

static int directoryIsEmpty(StrataVolume *volume, uint32_t directory) {
    uint32_t cursor = 0, node; char name[STRATA_LONGEST_NAME + 1];
    int status = strataNextEntry(volume, 0, directory, &cursor, &node, name);
    return status < 0 ? status : status == 0;
}

int strataUnlink(StrataVolume *volume, uint32_t directory, const char *name, uint32_t nameLength, uint32_t *nodeToFree) {
    *nodeToFree = 0;
    int status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE);
    FoundEntry found;
    if (status == 0) status = findEntry(volume, 0, directory, name, nameLength, &found, NULL);
    StrataNodeInformation information;
    if (status == 0) status = strataNodeInformation(volume, 0, found.nodeNumber, &information);
    if (status < 0) return status;
    if ((information.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY) {
        status = directoryIsEmpty(volume, found.nodeNumber);
        if (status < 0) return status;
        if (!status) return -X51ErrorNotEmpty;
    }
    status = setEntry(volume, directory, found.entryIndex, 0, NULL, 0);
    uint32_t remaining = 1;
    if (status == 0) status = changeLinkCount(volume, found.nodeNumber, -1, &remaining);
    if (status == 0 && remaining == 0) *nodeToFree = found.nodeNumber;
    return status;
}

int strataRename(StrataVolume *volume, uint32_t fromDirectory, const char *fromName, uint32_t fromLength,
                 uint32_t toDirectory, const char *toName, uint32_t toLength, uint32_t *nodeToFree) {
    *nodeToFree = 0;
    int status = nameIsUsable(toName, toLength);
    if (status == -X51ErrorExists) status = -X51ErrorInvalid;
    if (status == 0) status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE * 2);
    FoundEntry from, to; uint32_t freeEntry;
    if (status == 0) status = findEntry(volume, 0, fromDirectory, fromName, fromLength, &from, NULL);
    StrataNodeInformation moved, replaced;
    if (status == 0) status = strataNodeInformation(volume, 0, from.nodeNumber, &moved);
    if (status < 0) return status;
    int movesDirectory = (moved.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY;
    if (movesDirectory) {
        // A directory cannot go inside itself.
        for (uint32_t ancestor = toDirectory; ; ) {
            if (ancestor == from.nodeNumber) return -X51ErrorInvalid;
            if (ancestor == STRATA_ROOT_NODE) break;
            StrataNodeInformation information;
            status = strataNodeInformation(volume, 0, ancestor, &information);
            if (status < 0) return status;
            ancestor = information.parentOrDevice;
        }
    }
    status = findEntry(volume, 0, toDirectory, toName, toLength, &to, &freeEntry);
    if (status == 0) {
        if (to.nodeNumber == from.nodeNumber) return 0;
        status = strataNodeInformation(volume, 0, to.nodeNumber, &replaced);
        if (status < 0) return status;
        int replacesDirectory = (replaced.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY;
        if (movesDirectory && !replacesDirectory) return -X51ErrorNotDirectory;
        if (!movesDirectory && replacesDirectory) return -X51ErrorIsDirectory;
        if (replacesDirectory) {
            status = directoryIsEmpty(volume, to.nodeNumber);
            if (status <= 0) return status < 0 ? status : -X51ErrorNotEmpty;
        }
        uint32_t remaining = 1;
        status = setEntry(volume, toDirectory, to.entryIndex, from.nodeNumber, toName, toLength);
        if (status == 0) status = changeLinkCount(volume, to.nodeNumber, -1, &remaining);
        if (status == 0 && remaining == 0) *nodeToFree = to.nodeNumber;
    } else if (status == -X51ErrorNotFound) {
        status = setEntry(volume, toDirectory, freeEntry, from.nodeNumber, toName, toLength);
    }
    if (status == 0) status = setEntry(volume, fromDirectory, from.entryIndex, 0, NULL, 0);
    if (status == 0 && movesDirectory && fromDirectory != toDirectory) {
        StrataNode *node; CachedBlock *holder;
        status = writeNode(volume, from.nodeNumber, &node, &holder);
        if (status == 0) { diskSet(&node->parentOrDevice, toDirectory); releaseBlock(holder); }
    }
    return status;
}

int strataNextEntry(StrataVolume *volume, StrataView view, uint32_t directory, uint32_t *cursor,
                    uint32_t *nodeNumber, char name[STRATA_LONGEST_NAME + 1]) {
    const StrataNode *node; CachedBlock *holder;
    int status = readNode(volume, view, directory, &node, &holder);
    if (status < 0) return status;
    if (kindOf(node) != STRATA_KIND_DIRECTORY) { releaseBlock(holder); return -X51ErrorNotDirectory; }
    uint32_t entryCount = diskGet(node->size) / sizeof(StrataDirectoryEntry);
    while (*cursor < entryCount && status == 0) {
        CachedBlock *block;
        status = readTreeBlock(volume, node, *cursor / STRATA_ENTRIES_PER_BLOCK, &block);
        if (status < 0) break;
        if (!block) { *cursor = (*cursor / STRATA_ENTRIES_PER_BLOCK + 1) * STRATA_ENTRIES_PER_BLOCK; continue; }
        const StrataDirectoryEntry *entries = (const StrataDirectoryEntry *)block->contents;
        do {
            const StrataDirectoryEntry *entry = &entries[(*cursor)++ % STRATA_ENTRIES_PER_BLOCK];
            uint32_t length = diskGet(entry->nameLength);
            if (diskGet(entry->nodeNumber) && length <= STRATA_LONGEST_NAME) {
                *nodeNumber = diskGet(entry->nodeNumber);
                memcpy(name, entry->name, length);
                name[length] = 0;
                status = 1;
            }
        } while (status == 0 && *cursor % STRATA_ENTRIES_PER_BLOCK);
        releaseBlock(block);
    }
    releaseBlock(holder);
    return status;
}

int strataNameOfNode(StrataVolume *volume, StrataView view, uint32_t directory, uint32_t nodeNumber, char name[STRATA_LONGEST_NAME + 1]) {
    uint32_t cursor = 0, entryNode;
    int status;
    while ((status = strataNextEntry(volume, view, directory, &cursor, &entryNode, name)) == 1) if (entryNode == nodeNumber) return 0;
    return status < 0 ? status : -X51ErrorNotFound;
}

// MARK: - Node information

int strataNodeInformation(StrataVolume *volume, StrataView view, uint32_t nodeNumber, StrataNodeInformation *information) {
    const StrataNode *node; CachedBlock *holder;
    int status = readNode(volume, view, nodeNumber, &node, &holder);
    if (status < 0) return status;
    information->nodeNumber = nodeNumber;
    information->mode = diskGet(node->mode);
    information->linkCount = diskGet(node->linkCount);
    information->owner = diskGet(node->owner);
    information->group = diskGet(node->group);
    information->size = diskGet(node->size);
    information->createdTime = diskGet(node->createdTime);
    information->modifiedTime = diskGet(node->modifiedTime);
    information->changedTime = diskGet(node->changedTime);
    information->parentOrDevice = diskGet(node->parentOrDevice);
    information->dataBlockCount = diskGet(node->dataBlockCount);
    information->attributeBytes = diskGet(node->attributeBytes);
    releaseBlock(holder);
    return 0;
}

static int beginNodeChange(StrataVolume *volume, uint32_t nodeNumber, StrataNode **node, CachedBlock **holder) {
    int status = prepareToChange(volume, BLOCKS_PER_SMALL_CHANGE);
    if (status == 0) status = writeNode(volume, nodeNumber, node, holder);
    if (status == 0) diskSet(&(*node)->changedTime, currentTime(volume));
    return status;
}

int strataSetPermissions(StrataVolume *volume, uint32_t nodeNumber, uint32_t permissions) {
    StrataNode *node; CachedBlock *holder;
    int status = beginNodeChange(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    diskSet(&node->mode, kindOf(node) | (permissions & 07777));
    releaseBlock(holder);
    return 0;
}

int strataSetOwner(StrataVolume *volume, uint32_t nodeNumber, uint32_t owner, uint32_t group) {
    StrataNode *node; CachedBlock *holder;
    int status = beginNodeChange(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    diskSet(&node->owner, owner); diskSet(&node->group, group);
    releaseBlock(holder);
    return 0;
}

int strataSetModifiedTime(StrataVolume *volume, uint32_t nodeNumber, uint32_t modifiedTime) {
    StrataNode *node; CachedBlock *holder;
    int status = beginNodeChange(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    diskSet(&node->modifiedTime, modifiedTime);
    releaseBlock(holder);
    return 0;
}

// MARK: - Attributes
//
// A node's attributes share one block: for each, the name's length and the value's length
// (two bytes each, big-endian), the name, then the value.

typedef struct { uint32_t start, nameLength, valueLength, end; } AttributeRecord;

static uint32_t attributeRecordAt(const uint8_t *records, uint32_t position, uint32_t total, AttributeRecord *record) {
    if (position + 4 > total) return 0;
    record->start = position;
    record->nameLength = (uint32_t)records[position] << 8 | records[position + 1];
    record->valueLength = (uint32_t)records[position + 2] << 8 | records[position + 3];
    record->end = position + 4 + record->nameLength + record->valueLength;
    return record->end <= total;
}

static int findAttribute(const uint8_t *records, uint32_t total, const char *name, uint32_t nameLength, AttributeRecord *record) {
    for (uint32_t position = 0; attributeRecordAt(records, position, total, record); position = record->end) {
        if (record->nameLength == nameLength && memcmp(records + position + 4, name, nameLength) == 0) return 1;
    }
    return 0;
}

int strataGetAttribute(StrataVolume *volume, StrataView view, uint32_t nodeNumber, const char *name, void *value, uint32_t capacity) {
    const StrataNode *node; CachedBlock *holder, *block;
    int status = readNode(volume, view, nodeNumber, &node, &holder);
    if (status < 0) return status;
    uint32_t total = diskGet(node->attributeBytes);
    status = -X51ErrorNoAttribute;
    if (total && total <= STRATA_BLOCK_SIZE) {
        int readStatus = readPointer(volume, &node->attributeRoot, &block);
        if (readStatus < 0) { releaseBlock(holder); return readStatus; }
        AttributeRecord record;
        if (findAttribute(block->contents, total, name, (uint32_t)strlen(name), &record)) {
            uint32_t copied = record.valueLength < capacity ? record.valueLength : capacity;
            memcpy(value, block->contents + record.start + 4 + record.nameLength, copied);
            status = (int)record.valueLength;
        }
        releaseBlock(block);
    }
    releaseBlock(holder);
    return status;
}

int strataSetAttribute(StrataVolume *volume, uint32_t nodeNumber, const char *name, const void *value, uint32_t byteCount) {
    uint32_t nameLength = (uint32_t)strlen(name);
    if (nameLength == 0 || nameLength > STRATA_LONGEST_NAME) return -X51ErrorInvalid;
    if (byteCount > STRATA_BLOCK_SIZE) return -X51ErrorNoSpace;
    int status = prepareToAdd(volume, 1);
    StrataNode *node; CachedBlock *holder, *block;
    if (status == 0) status = writeNode(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    status = writePointer(volume, &node->attributeRoot, &block);
    if (status < 0) { releaseBlock(holder); return status; }
    uint8_t *records = block->contents;
    uint32_t total = diskGet(node->attributeBytes);
    AttributeRecord record;
    int exists = findAttribute(records, total, name, nameLength, &record);
    uint32_t oldLength = exists ? record.end - record.start : 0, newLength = 4 + nameLength + byteCount;
    if (total - oldLength + newLength > STRATA_BLOCK_SIZE) {
        status = -X51ErrorNoSpace;
    } else {
        if (exists) {
            memmove(records + record.start, records + record.end, total - record.end);
            total -= oldLength;
        }
        uint8_t *added = records + total;
        added[0] = (uint8_t)(nameLength >> 8); added[1] = (uint8_t)nameLength;
        added[2] = (uint8_t)(byteCount >> 8); added[3] = (uint8_t)byteCount;
        memcpy(added + 4, name, nameLength);
        memcpy(added + 4 + nameLength, value, byteCount);
        total += newLength;
        memset(records + total, 0, STRATA_BLOCK_SIZE - total);
        diskSet(&node->attributeBytes, total);
        diskSet(&node->changedTime, currentTime(volume));
    }
    releaseBlock(block);
    if (diskGet(node->attributeBytes) == 0) releasePointer(volume, &node->attributeRoot);
    releaseBlock(holder);
    return status;
}

int strataRemoveAttribute(StrataVolume *volume, uint32_t nodeNumber, const char *name) {
    int status = strataGetAttribute(volume, 0, nodeNumber, name, NULL, 0);
    if (status < 0) return status;
    StrataNode *node; CachedBlock *holder, *block;
    status = beginNodeChange(volume, nodeNumber, &node, &holder);
    if (status < 0) return status;
    status = writePointer(volume, &node->attributeRoot, &block);
    if (status == 0) {
        uint32_t total = diskGet(node->attributeBytes);
        AttributeRecord record;
        if (findAttribute(block->contents, total, name, (uint32_t)strlen(name), &record)) {
            memmove(block->contents + record.start, block->contents + record.end, total - record.end);
            total -= record.end - record.start;
            memset(block->contents + total, 0, STRATA_BLOCK_SIZE - total);
            diskSet(&node->attributeBytes, total);
        }
        releaseBlock(block);
        if (total == 0) releasePointer(volume, &node->attributeRoot);
    }
    releaseBlock(holder);
    return status;
}

int strataListAttributes(StrataVolume *volume, StrataView view, uint32_t nodeNumber, char *names, uint32_t capacity) {
    const StrataNode *node; CachedBlock *holder, *block;
    int status = readNode(volume, view, nodeNumber, &node, &holder);
    if (status < 0) return status;
    uint32_t total = diskGet(node->attributeBytes), used = 0;
    if (total && total <= STRATA_BLOCK_SIZE) {
        status = readPointer(volume, &node->attributeRoot, &block);
        if (status < 0) { releaseBlock(holder); return status; }
        AttributeRecord record;
        for (uint32_t position = 0; attributeRecordAt(block->contents, position, total, &record); position = record.end) {
            if (used + record.nameLength + 1 > capacity) break;
            memcpy(names + used, block->contents + position + 4, record.nameLength);
            used += record.nameLength;
            names[used++] = 0;
        }
        releaseBlock(block);
    }
    releaseBlock(holder);
    return (int)used;
}

// MARK: - Layers

static StrataLayer *findLayer(StrataVolume *volume, const char *name) {
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS; slot++) {
        StrataLayer *layer = &volume->header->layers[slot];
        if (diskGet(layer->generation) && strcmp(layer->name, name) == 0) return layer;
    }
    return NULL;
}

int strataCreateLayer(StrataVolume *volume, const char *name) {
    uint32_t nameLength = (uint32_t)strlen(name);
    if (nameLength > STRATA_LONGEST_LAYER_NAME) return -X51ErrorNameTooLong;
    int status = nameIsUsable(name, nameLength);
    if (status < 0) return status;
    if (findLayer(volume, name)) return -X51ErrorExists;
    StrataLayer *layer = NULL;
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS && !layer; slot++) {
        if (diskGet(volume->header->layers[slot].generation) == 0) layer = &volume->header->layers[slot];
    }
    if (!layer) return -X51ErrorNoSpace;
    copyName(layer->name, name, sizeof layer->name);
    noteChange(volume);
    status = commitKeepingLayer(volume, layer);
    if (status < 0) memset(layer, 0, sizeof *layer);
    return status;
}

int strataDeleteLayer(StrataVolume *volume, const char *name) {
    StrataLayer *layer = findLayer(volume, name);
    if (!layer) return -X51ErrorNotFound;
    memset(layer, 0, sizeof *layer);
    noteChange(volume);
    int status = strataCommit(volume);
    return status < 0 ? status : rebuildFreeSpace(volume);
}

int strataLayerAt(StrataVolume *volume, uint32_t index, StrataLayerInformation *information) {
    uint32_t previousGeneration = 0;
    for (;;) {
        StrataLayer *next = NULL; uint32_t nextSlot = 0;
        for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS; slot++) {
            uint32_t generation = diskGet(volume->header->layers[slot].generation);
            if (generation > previousGeneration && (!next || generation < diskGet(next->generation))) { next = &volume->header->layers[slot]; nextSlot = slot; }
        }
        if (!next) return 0;
        previousGeneration = diskGet(next->generation);
        if (index-- == 0) {
            memcpy(information->name, next->name, sizeof information->name);
            information->generation = previousGeneration;
            information->createdTime = diskGet(next->createdTime);
            information->view = nextSlot + 1;
            return 1;
        }
    }
}

// MARK: - Verification

int strataVerify(StrataVolume *volume, StrataVerification *result) {
    memset(result, 0, sizeof *result);
    int status = strataCommit(volume);
    if (status < 0) return status;
    // Read from the device, not from what is remembered of it.
    for (uint32_t index = 0; index < volume->cacheBlockCount; index++) {
        CachedBlock *block = &volume->cachedBlocks[index];
        if (block->blockNumber && !block->holdCount) forgetCachedBlock(volume, block);
    }
    TreeWalk walk = { volume, result };
    status = walkNodeTable(&walk, &volume->header->nodeTable);
    for (uint32_t slot = 0; slot < STRATA_MAXIMUM_LAYERS && status == 0; slot++) {
        if (diskGet(volume->header->layers[slot].generation)) status = walkNodeTable(&walk, &volume->header->layers[slot].nodeTable);
    }
    if (status < 0) return status;

    uint32_t nodeCount = diskGet(volume->header->nodeTable.size) / sizeof(StrataNode);
    size_t countBytes = nodeCount * sizeof(uint32_t);
    uint32_t *linkCounts = allocateCleared(&volume->device, countBytes);
    if (!linkCounts) return -X51ErrorOutOfMemory;
    linkCounts[STRATA_ROOT_NODE] = 1;
    char name[STRATA_LONGEST_NAME + 1];
    for (uint32_t number = 1; number < nodeCount; number++) {
        StrataNodeInformation information;
        if (strataNodeInformation(volume, 0, number, &information) < 0 || (information.mode & STRATA_KIND_MASK) != STRATA_KIND_DIRECTORY) continue;
        uint32_t cursor = 0, child;
        while (strataNextEntry(volume, 0, number, &cursor, &child, name) == 1) {
            StrataNodeInformation childInformation;
            if (child >= nodeCount || strataNodeInformation(volume, 0, child, &childInformation) < 0
                || ((childInformation.mode & STRATA_KIND_MASK) == STRATA_KIND_DIRECTORY && childInformation.parentOrDevice != number)) result->badDirectoryEntries++;
            else linkCounts[child]++;
        }
    }
    for (uint32_t number = 1; number < nodeCount; number++) {
        StrataNodeInformation information;
        if (strataNodeInformation(volume, 0, number, &information) < 0) continue;
        if (information.linkCount != linkCounts[number]) result->wrongLinkCounts++;
    }
    volume->device.releaseMemory(volume->device.context, linkCounts, countBytes);
    return 0;
}
