ENTRY(kernelStart)
KERNEL_BASE = 0xB0000000;
SECTIONS {
    . = KERNEL_BASE;
    .vectors : AT(ADDR(.vectors) - KERNEL_BASE) { KEEP(*(.vectors)) }
    .text : AT(ADDR(.text) - KERNEL_BASE) { *(.text .text.*) }
    .rodata : AT(ADDR(.rodata) - KERNEL_BASE) { *(.rodata .rodata.*) }
    .data : AT(ADDR(.data) - KERNEL_BASE) { *(.data .data.* .sdata .sdata.*) }
    .bss : AT(ADDR(.bss) - KERNEL_BASE) { *(.bss .bss.* .sbss .sbss.* COMMON) }
    . = ALIGN(4096);
    kernelImageEnd = .;
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu.attributes) }
}
