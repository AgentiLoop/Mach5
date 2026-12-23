ENTRY(kernelPhysicalStart)
KERNEL_BASE = 0xFFFFFF8000000000;
SECTIONS {
    . = KERNEL_BASE;
    .start : AT(ADDR(.start) - KERNEL_BASE) { KEEP(*(.start)) }
    .text : AT(ADDR(.text) - KERNEL_BASE) { *(.text .text.*) }
    .rodata : AT(ADDR(.rodata) - KERNEL_BASE) { *(.rodata .rodata.*) }
    .data : AT(ADDR(.data) - KERNEL_BASE) { *(.data .data.*) }
    .bss : AT(ADDR(.bss) - KERNEL_BASE) { *(.bss .bss.* COMMON) }
    . = ALIGN(4096);
    kernelImageEnd = .;
    kernelPhysicalStart = kernelStart - KERNEL_BASE;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) }
}
