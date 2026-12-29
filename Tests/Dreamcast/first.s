; A first program: interrupts by the monitor and by a timer, a controller, a list for the graphics chip by store queues and by DMA.
        mov.l Lvector,r0
        ldc r0,vbr
        mov.l Lpriority,r1          ; the timer's interrupt is of level 15
        mov.l Lf000,r0
        mov.w r0,@r1
        mov.l Ltimer,r1
        mov.l Lthousand,r0
        mov.l r0,@(8,r1)            ; TCOR0
        mov.l r0,@(12,r1)           ; TCNT0
        mov #0x20,r0
        add #16,r1
        mov.w r0,@r1                ; TCR0: it interrupts
        mov.l Ltimer,r1
        add #4,r1
        mov #1,r0
        mov.b r0,@r1                ; TSTR
        mov.l Lmask6,r1             ; Holly's line 6: the blank, and the end of the picture
        mov.l Lwanted,r0
        mov.l r0,@r1
        mov.l Lstatus,r0
        ldc r0,sr
; A list through the store queues.
        mov.l Lqueue,r1
        mov.l Lqacr,r2
        mov #0x10,r0
        mov.l r0,@r2
        mov.l r0,@(4,r2)
        mov.l Llist,r2
        mov #3,r4                   ; so many times 32 bytes
again:  mov #8,r3
        mov r1,r5
words:  mov.l @r2+,r0
        mov.l r0,@r5
        dt r3
        bf/s words
        add #4,r5
        pref @r1
        dt r4
        bf/s again
        add #32,r1
; And the end of another by DMA.
        mov.l Lchannel,r1
        mov.l Lend,r0
        mov.l r0,@r1
        mov.l Ldma,r1
        mov.l Laim,r0
        mov.l r0,@r1
        mov #64,r0
        mov.l r0,@(4,r1)
        mov #1,r0
        mov.l r0,@(8,r1)
; The controller.
        mov.l Lmaple,r1
        mov.l Lask,r0
        mov.l r0,@(4,r1)
        mov #1,r0
        mov.l r0,@(20,r1)
        mov.l r0,@(24,r1)
; Now it has a picture made, and sleeps for ever.
        mov.l Lrender,r1
        mov.l r0,@r1
sleeps: sleep
        bra sleeps
        nop
        .align 4
Lvector: .long vector
Lpriority: .long 0xFFD00004
Lf000:  .long 0xF000
Ltimer: .long 0xFFD80000
Lthousand: .long 999
Lmask6: .long 0xA05F6930
Lwanted: .long 0x0000000C
Lstatus: .long 0x40000000
Lqueue: .long 0xE0000000
Lqacr:  .long 0xFF000038
Llist:  .long list
Lchannel: .long 0xFFA00020
Lend:   .long other
Ldma:   .long 0xA05F6800
Laim:   .long 0x10000000
Lmaple: .long 0xA05F6C00
Lask:   .long ask
Lrender: .long 0xA05F8014
; 32 bytes each: DMA wants them at such places.
        .align 32
list:   .long 0x80000000
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0
        .long 0xF0000000
        .long 0x43000000
        .long 0x43000000
        .long 0x3F800000
        .long 0
        .long 0
        .long 0xFFFF0000
        .long 0
        .space 32
other:  .long 0x82000000
        .space 28
        .space 32
ask:    .long 0x00000000
        .long answer
        .long 0x00002001
        .long 0x00000001
        .long answer2
        .long 0x01002009
        .long 0x01000000
        .long 0x80010001
        .long answer3
        .long 0x01406009
        .long 0x01000000
        .align 32
answer: .space 128
answer2: .space 32
answer3: .space 32
counts: .space 16
vector: .space 0x600
; What interrupts.
        mov.l r0,@-r15
        mov.l Hcode,r0
        mov.l @r0,r0
        mov.l Htimer,r1
        cmp/eq r0,r1
        bt byTimer
        mov.l Hhappened,r1          ; Holly: what it was is taken back
        mov.l @r1,r0
        mov.l r0,@r1
        mov.l Hcounts,r1
        mov.l r0,@(8,r1)
        mov.l @r1,r0
        add #1,r0
        mov.l r0,@r1
        bra back
        nop
byTimer: mov.l Hcontrol,r1
        mov #0x20,r0
        mov.w r0,@r1
        mov.l Hcounts,r1
        mov.l @(4,r1),r0
        add #1,r0
        mov.l r0,@(4,r1)
back:   mov.l @r15+,r0
        rte
        nop
        .align 4
Hcode:  .long 0xFF000028
Htimer: .long 0x400
Hhappened: .long 0xA05F6900
Hcounts: .long counts
Hcontrol: .long 0xFFD80010
