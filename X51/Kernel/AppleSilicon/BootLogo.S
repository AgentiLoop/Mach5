// What the display shows while X51 starts: its icon, and below it its name (Tools/buildemblem.c).
    .section .rodata
    .globl  bootLogo
    .balign 4
bootLogo:
    .incbin BOOT_LOGO
