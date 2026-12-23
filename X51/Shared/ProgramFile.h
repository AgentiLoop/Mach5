// Programs and the kernel are ELF files, of the processor's own width and byte order. Only
// what loading one needs.
#ifndef PROGRAM_FILE_H
#define PROGRAM_FILE_H

#include <stdint.h>

struct ElfHeader {
    uint8_t identification[16];
    uint16_t type, machine;
    uint32_t version;
    uintptr_t entry, programHeaderOffset, sectionHeaderOffset;
    uint32_t flags;
    uint16_t headerSize, programHeaderSize, programHeaderCount;
};

#if __SIZEOF_POINTER__ == 8
struct ElfProgramHeader { uint32_t type, flags; uintptr_t offset, virtualAddress, physicalAddress, fileSize, memorySize, alignment; };
#define ELF_WIDTH 2
#else
struct ElfProgramHeader { uint32_t type; uintptr_t offset, virtualAddress, physicalAddress, fileSize, memorySize; uint32_t flags, alignment; };
#define ELF_WIDTH 1
#endif
_Static_assert(sizeof(struct ElfProgramHeader) == (ELF_WIDTH == 2 ? 56 : 32), "as in the file");

#if __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
#define ELF_BYTE_ORDER 2
#else
#define ELF_BYTE_ORDER 1
#endif

#if defined(__powerpc__)
#define ELF_MACHINE 20
#elif defined(__aarch64__)
#define ELF_MACHINE 183
#endif

#define ELF_TYPE_PROGRAM 2
#define ELF_SEGMENT_LOADED 1

static inline int isProgramFile(const struct ElfHeader *header) {
    const uint8_t *mark = header->identification;
    return mark[0] == 0x7F && mark[1] == 'E' && mark[2] == 'L' && mark[3] == 'F' && mark[4] == ELF_WIDTH && mark[5] == ELF_BYTE_ORDER
        && header->machine == ELF_MACHINE && header->type == ELF_TYPE_PROGRAM;
}

#endif
