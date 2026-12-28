// The Mach5 boot ROM: finds the X51 kernel on the Strata volume in the drive, loads it and
// starts it. It reads the volume with a small reader of its own and never writes.
#include <stdint.h>
#include "Mach5Board.h"
#include "ProgramFile.h"
#include "StrataFormat.h"

#if defined(__aarch64__)
#define PROCESSOR_NAME "Arm64"
#else
#define PROCESSOR_NAME "PowerPC 750"
#endif
#define KERNEL_DIRECTORY "System"
#define KERNEL_NAME "Kernel"
#define LARGEST_KERNEL (4u << 20)

void enterKernel(uintptr_t entryAddress) __attribute__((noreturn));

static uint8_t kernelFile[LARGEST_KERNEL] __attribute__((section(".bss"), aligned(4096)));
#undef LARGEST_KERNEL

static void printCharacter(char character) { writeBoardRegister(CONSOLE_BASE, CONSOLE_TRANSMIT, (uint8_t)character); }
static void printText(const char *text) { while (*text) printCharacter(*text++); }
static void printNumber(uint32_t number) {
    if (number >= 10) printNumber(number / 10);
    printCharacter((char)('0' + number % 10));
}
static void printHexadecimal(uintptr_t number) {
    for (int shift = sizeof number * 8 - 4; shift >= 0; shift -= 4) printCharacter("0123456789abcdef"[number >> shift & 15]);
}

static void stopBooting(const char *reason) {
    printText("Mach5 cannot start: ");
    printText(reason);
    printText("\n");
    for (;;) {}
}

void bootException(uintptr_t address, uintptr_t dataAddress) {
    printText("Exception at ");
    printHexadecimal(address);
    printText(", data address ");
    printHexadecimal(dataAddress);
    printText("\n");
    stopBooting("the boot ROM met an exception");
}

void *memcpy(void *destination, const void *source, __SIZE_TYPE__ count) {
    uint8_t *to = destination; const uint8_t *from = source;
    while (count--) *to++ = *from++;
    return destination;
}
void *memset(void *destination, int value, __SIZE_TYPE__ count) {
    uint8_t *to = destination;
    while (count--) *to++ = (uint8_t)value;
    return destination;
}

static int readBlock(uint32_t blockNumber, void *memory) {
    writeBoardRegister(VAULT_BASE, VAULT_BLOCK_NUMBER, blockNumber);
    writeBoardRegister(VAULT_BASE, VAULT_TRANSFER_COUNT, 1);
    writeBoardRegister(VAULT_BASE, VAULT_MEMORY_ADDRESS, (uint32_t)(uintptr_t)memory);
    writeBoardRegister(VAULT_BASE, VAULT_COMMAND, VAULT_COMMAND_READ);
    uint32_t status;
    do status = readBoardRegister(VAULT_BASE, VAULT_STATUS); while (status & VAULT_STATUS_BUSY);
    writeBoardRegister(VAULT_BASE, VAULT_STATUS, VAULT_STATUS_FINISHED | VAULT_STATUS_FAILED);
    return status & VAULT_STATUS_FINISHED;
}

static void readChecked(const StrataPointer *pointer, void *memory) {
    if (!readBlock(diskGet(pointer->blockNumber), memory)) stopBooting("the drive reported an error");
    if (strataChecksum(memory) != diskGet(pointer->checksum)) stopBooting("a block on the volume is damaged");
}

// One buffer per level, so that reading a file in order reads each pointer block once.
static uint8_t treeBuffers[STRATA_DEEPEST_TREE + 1][STRATA_BLOCK_SIZE] __attribute__((aligned(4096)));
static uint32_t treeBufferBlock[STRATA_DEEPEST_TREE + 1];

// Block `fileBlock` of the node's contents, or 0 for a hole.
static const void *readFileBlock(const StrataNode *node, uint32_t fileBlock) {
    uint32_t level = diskGet(node->treeDepth);
    if (level > STRATA_DEEPEST_TREE) stopBooting("a file's tree is damaged");
    const StrataPointer *pointer = &node->dataRoot;
    for (;; level--) {
        uint32_t blockNumber = diskGet(pointer->blockNumber);
        if (blockNumber == 0) return 0;
        if (treeBufferBlock[level] != blockNumber) {
            readChecked(pointer, treeBuffers[level]);
            treeBufferBlock[level] = blockNumber;
        }
        if (level == 0) return treeBuffers[0];
        pointer = &((const StrataPointer *)treeBuffers[level])[fileBlock >> (8 * (level - 1)) & 255];
    }
}

static StrataHeader volumeHeader, candidateHeader;

static void findVolume(void) {
    uint32_t bestGeneration = 0;
    for (uint32_t block = 0; block < STRATA_HEADER_COUNT; block++) {
        if (!readBlock(block, &candidateHeader) || diskGet(candidateHeader.magic) != STRATA_MAGIC) continue;
        uint32_t recorded = diskGet(candidateHeader.checksum);
        diskSet(&candidateHeader.checksum, 0);
        if (strataChecksum(&candidateHeader) != recorded || diskGet(candidateHeader.generation) <= bestGeneration) continue;
        bestGeneration = diskGet(candidateHeader.generation);
        volumeHeader = candidateHeader;
    }
    if (!bestGeneration) stopBooting("the drive holds no Strata volume");
}

static StrataNode readNode(uint32_t nodeNumber) {
    const StrataNode *nodes = readFileBlock(&volumeHeader.nodeTable, nodeNumber / STRATA_NODES_PER_BLOCK);
    if (!nodes) stopBooting("a node is missing");
    return nodes[nodeNumber % STRATA_NODES_PER_BLOCK];
}

static int namesMatch(const char *left, const char *right) {
    while (*left && *left == *right) { left++; right++; }
    return *left == *right;
}

static StrataNode findIn(const StrataNode *directory, const char *name) {
    uint32_t blockCount = diskGet(directory->size) / STRATA_BLOCK_SIZE;
    for (uint32_t block = 0; block < blockCount; block++) {
        const StrataDirectoryEntry *entries = readFileBlock(directory, block);
        for (uint32_t slot = 0; entries && slot < STRATA_ENTRIES_PER_BLOCK; slot++) {
            if (diskGet(entries[slot].nodeNumber) && namesMatch(entries[slot].name, name)) return readNode(diskGet(entries[slot].nodeNumber));
        }
    }
    printText(name);
    stopBooting(": not found on the volume");
    return *directory;
}

void bootMain(void) {
    uint32_t megahertz = readBoardRegister(KEYSTONE_BASE, KEYSTONE_CORE_MEGAHERTZ);
    printText("\nMach5 " PROCESSOR_NAME ", ");
    if (megahertz) { printNumber(megahertz); printText(" MHz, "); }
    uint32_t megabytes = readBoardRegister(KEYSTONE_BASE, KEYSTONE_MEMORY_SIZE) / 0x100000 + readBoardRegister(KEYSTONE_BASE, KEYSTONE_MORE_MEMORY_SIZE) / 0x100000;
#ifdef __aarch64__
    megabytes += readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE) / 0x100000;       // X51 has it for programs too
#endif
    printNumber(megabytes);
    printText(" MB\n");
    if (!readBoardRegister(VAULT_BASE, VAULT_PRESENT)) stopBooting("there is no drive");
    memset(treeBufferBlock, 0, sizeof treeBufferBlock);
    findVolume();
    StrataNode root = readNode(STRATA_ROOT_NODE);
    StrataNode system = findIn(&root, KERNEL_DIRECTORY);
    StrataNode kernel = findIn(&system, KERNEL_NAME);
    uint32_t size = diskGet(kernel.size);
    if (size > sizeof kernelFile) stopBooting("the kernel is too large");
    for (uint32_t offset = 0; offset < size; offset += STRATA_BLOCK_SIZE) {
        const void *contents = readFileBlock(&kernel, offset / STRATA_BLOCK_SIZE);
        if (contents) memcpy(kernelFile + offset, contents, STRATA_BLOCK_SIZE);
        else memset(kernelFile + offset, 0, STRATA_BLOCK_SIZE);
    }
    const struct ElfHeader *header = (const struct ElfHeader *)kernelFile;
    if (size < sizeof *header || !isProgramFile(header)) stopBooting("the kernel is not a program for this processor");
    uintptr_t entryAddress = header->entry;
    for (uint32_t index = 0; index < header->programHeaderCount; index++) {
        const struct ElfProgramHeader *segment = (const struct ElfProgramHeader *)(kernelFile + header->programHeaderOffset + index * header->programHeaderSize);
        if (segment->type != ELF_SEGMENT_LOADED) continue;
        memcpy((void *)segment->physicalAddress, kernelFile + segment->offset, segment->fileSize);
        memset((uint8_t *)segment->physicalAddress + segment->fileSize, 0, segment->memorySize - segment->fileSize);
        if (header->entry >= segment->virtualAddress && header->entry - segment->virtualAddress < segment->memorySize) {
            entryAddress = header->entry - segment->virtualAddress + segment->physicalAddress;
        }
    }
    enterKernel(entryAddress);
}
