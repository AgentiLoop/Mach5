; Started from a disc: reads two sectors of a file by the calls of the ROM, takes the interrupt back by a call that leads on to `after`.
start:  mov.l Lcommand,r4
        mov.l Lwhat,r5
        mov #0,r6
        mov #0,r7
        mov.l Lrom,r8
        mov.l @r8,r8
        jsr @r8
        nop
        mov r0,r9
asks:   mov r9,r4
        mov.l Lstate,r5
        mov #0,r6
        mov #1,r7
        jsr @r8
        nop
        mov #1,r1
        cmp/eq r0,r1
        bt asks
        mov.l Lresult,r1
        mov.l r0,@r1
        mov.l Lafter,r4
        mov #77,r5
        mov #0,r6
        mov #5,r7
        jsr @r8
        nop
        mov.l Lresult,r1
        mov #1,r0
        mov.l r0,@(8,r1)
ends:   bra ends
        nop
after:  mov.l Lresult,r1
        rts
        mov.l r4,@(4,r1)
        .align 4
Lcommand: .long 17
Lwhat:  .long what
Lrom:   .long 0x8C0000BC
Lstate: .long state
Lresult: .long result
Lafter: .long after
what:   .long 45198 2 0x0C100000 0
state:  .space 16
result: .space 16
