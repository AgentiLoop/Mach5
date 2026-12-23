ENTRY(resetEntry)
SECTIONS {
    . = 0xFFF00000;
    .reset : { KEEP(*(.reset)) }
    . = 0xFFF02000;
    .text : { *(.text .text.*) }
    .rodata : { *(.rodata .rodata.* .data .data.*) }
    /* Scratch memory above everything the kernel image is loaded into. */
    .bss 0x00C00000 (NOLOAD) : { *(.bss .bss.* COMMON) }
    /DISCARD/ : { *(.comment) *(.note*) *(.eh_frame*) *(.gnu.attributes) }
}
