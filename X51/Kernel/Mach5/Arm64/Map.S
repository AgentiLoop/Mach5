// Where the kernel on an Arm64 Mach5 finds memory and the board.
#include "Translation.h"
#define KERNEL_BASE     0xFFFFFF8000000000

    .data
    .balign 4096
    .globl  kernelLevel1
kernelLevel1:                   // a gigabyte each, from KERNEL_BASE, which is physical 0
    .quad   kernelLevel2Memory - KERNEL_BASE + DESCRIPTOR_TABLE
    .quad   0x40000000 + BLOCK_MEMORY       // main memory to KERNEL_REACHES, then video memory
    .quad   0x80000000 + BLOCK_MEMORY
    .quad   kernelLevel2Board - KERNEL_BASE + DESCRIPTOR_TABLE
    .set    address, 0x100000000            // KEYSTONE_MORE_MEMORY
    .rept   4
    .quad   address + BLOCK_MEMORY
    .set    address, address + 0x40000000
    .endr
    .fill   504, 8, 0
kernelLevel2Memory:             // two megabytes each: the first 1024 MB of memory
    .set    address, 0
    .rept   512
    .quad   address + BLOCK_MEMORY
    .set    address, address + 0x200000
    .endr
kernelLevel2Board:              // from 0xC0000000: the board's registers
    .fill   384, 8, 0
    .quad   0xF0000000 + BLOCK_BOARD
    .fill   127, 8, 0
