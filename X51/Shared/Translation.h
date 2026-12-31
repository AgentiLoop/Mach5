// How the boot ROM and the kernel have an Arm64 processor translate addresses: pages of 4 KB,
// 39-bit addresses, so three levels of tables; the low half for programs, the high half for the
// kernel. For C and assembly source.
#ifndef ARM64_TRANSLATION_H
#define ARM64_TRANSLATION_H

// MAIR: 0 is memory, cached; 1 is the board's registers; 2 is memory that is not cached.
#ifdef APPLE_SILICON
#define MEMORY_ATTRIBUTES 0x044400FF    // there the registers must not answer a write before it is done, but on PCI Express (3) they must
#define BLOCK_PCI 0x6000000000040D
#else
#define MEMORY_ATTRIBUTES 0x4404FF
#endif

// TCR: both halves 39 bits and 4 KB pages, tables cached and shared, 40-bit physical addresses,
// 16-bit space identifiers in TTBR0.
#define TRANSLATION_CONTROL 0x12B5193519
#define TRANSLATION_CONTROL_NO_KERNEL 0x800000      // the high half leads nowhere

// SCTLR: translation, caches, stack alignment checks; programs may use dc zva and read the cache's
// line size.
#define SYSTEM_CONTROL 0x34D5D81D

#define DESCRIPTOR_TABLE        3
#define DESCRIPTOR_READ_ONLY    0x80
#define BLOCK_MEMORY            0x701               // valid, shared, used
#define BLOCK_GLASS             0x60000000000709    // attribute 2, never executed
#define BLOCK_BOARD             0x60000000000405    // attribute 1, never executed

#endif
