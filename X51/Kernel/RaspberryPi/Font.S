// The letters of what the kernel says on the monitor: one of X51's own fonts (Tools/buildfont.c).
    .section .rodata
    .globl  messageFont
    .balign 4
messageFont:
    .incbin MESSAGE_FONT
