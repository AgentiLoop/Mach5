// Where an M1 Mac has its memory and devices, and what its iBoot tells whoever it starts. For C and assembly source.
// Only facts of the hardware are from others' work (Asahi Linux's documentation and device trees); no code is.
#ifndef X51_APPLE_M1_H
#define X51_APPLE_M1_H

#define BOARD_NAME          "Apple M1"

// Memory is from 32 GB on. What iBoot has put there (this image, its own data, the volume behind the image) is in the first
// part, which X51 leaves alone; the kernel moves itself behind that. The Makefile has the same number for the linker.
#define MEMORY_BEGIN        0x800000000
#define MEMORY_START        0x820000000         // what the kernel counts its pages from
#define MEMORY_NEEDED       0x40000000          // from there on, at least

#define DEVICES_START       0x200000000         // the gigabyte with all of the devices below
#define CONSOLE_ADDRESS     0x235200000         // UART 0, on the pins of a USB-C socket
#define CONSOLE_INTERRUPT   605
#define INTERRUPTS_ADDRESS  0x23B100000         // Apple's own controller, the first kind
#define WATCHDOG_ADDRESS    0x23D2B0000

// What iBoot's boot arguments have at which byte. x0 has their address.
#define BOOT_VIRTUAL_BASE   8
#define BOOT_MEMORY_BASE    16
#define BOOT_MEMORY_SIZE    24
#define BOOT_END_OF_DATA    32                  // of everything iBoot has loaded
#define BOOT_GLASS_ADDRESS  40
#define BOOT_GLASS_ROW      56
#define BOOT_GLASS_WIDTH    64
#define BOOT_GLASS_HEIGHT   72
#define BOOT_GLASS_DEPTH    80
#define BOOT_BYTES          112

// ./m1.sh puts this before a volume, and both behind the kernel, at a multiple of so many bytes.
#define VOLUME_ALIGNMENT    0x4000
#define VOLUME_MARK         0x656D756C6F563135  // "51Volume"

#ifndef __ASSEMBLER__
#include <stdint.h>
typedef struct {
    uint16_t revision, version;
    uint64_t virtualBase, memoryBase, memorySize, endOfData;
    uint64_t glassAddress, glassIsUsed, glassBytesPerRow, glassWidth, glassHeight, glassDepth;
    uint32_t machine;
    uint64_t deviceTree;
    uint32_t deviceTreeBytes;
} BootArguments;
_Static_assert(sizeof(BootArguments) == BOOT_BYTES, "iBoot's layout");
extern BootArguments bootArguments;     // Start.S
extern uint64_t volumeAddress;          // where one would be behind the image

// MemorySize.c
void mapGlass(uint64_t start, uint64_t end);
#endif
#endif
