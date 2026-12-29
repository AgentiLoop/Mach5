; A small program for the Dreamcast that comes with Dcast: an airplane of paper over the sea, behind panes of glass that go through each
; other. The cross or the stick flies it, A paints it red, and it hums.
        mov.l Lqacr,r1              ; the store queues lead to the tile accelerator
        mov #0x10,r0
        mov.l r0,@r1
        mov.l r0,@(4,r1)
        mov.l Lmaple,r1
        mov.l Lask,r0
        mov.l r0,@(4,r1)
        mov #1,r0
        mov.l r0,@(20,r1)
        mov.l Lnumbers,r1
        fmov.s @r1+,fr12            ; where it is
        fmov.s @r1+,fr13
        fmov.s @r1+,fr14            ; how far it goes at once
        fmov.s @r1+,fr15            ; what the stick's number is worth
        fmov.s @r1+,fr8             ; the ends of the picture
        fmov.s @r1+,fr9
        fmov.s @r1+,fr10
        fmov.s @r1+,fr11
        mov.l Lwave,r1              ; what hums: 16 samples up, 16 down, over and over
        mov.l Lup,r0
        mov #8,r4
wave:   mov.l r0,@r1
        dt r4
        bf/s wave
        add #4,r1
        mov.l Lwave,r1
        mov.l Ldown,r0
        add #32,r1
        mov #8,r4
other:  mov.l r0,@r1
        dt r4
        bf/s other
        add #4,r1
        mov.l Lvoice,r1
        mov.l Lsettings,r2
        mov #10,r4
        add #4,r1
voice:  mov.l @r2+,r0
        mov.l r0,@r1
        dt r4
        bf/s voice
        add #4,r1
        mov.l Lloud,r1
        mov #15,r0
        mov.l r0,@r1
frame:  mov.l Lhappened,r8          ; until the monitor begins again
        mov #8,r0
        mov.l r0,@r8
wait:   mov.l @r8,r0
        tst #8,r0
        bt wait
        mov.l Lmaple,r1             ; the controller
        mov #1,r0
        mov.l r0,@(24,r1)
asked:  mov.l @(24,r1),r0
        tst #1,r0
        bf asked
        mov #-1,r5                  ; white
        mov.l Lanswer,r2
        mov.l @r2,r0
        mov #-1,r1
        cmp/eq r0,r1
        bt nobody
        mov.l @(8,r2),r3
        not r3,r0
        tst #16,r0
        bt/s down
        nop
        fsub fr14,fr13
down:   tst #32,r0
        bt/s left
        nop
        fadd fr14,fr13
left:   tst #64,r0
        bt/s right
        nop
        fsub fr14,fr12
right:  tst #128,r0
        bt/s button
        nop
        fadd fr14,fr12
button: tst #4,r0
        bt/s stick
        nop
        mov.l Lred,r5
stick:  mov.l @(12,r2),r0
        extu.b r0,r4
        add #-128,r4
        lds r4,fpul
        float fpul,fr0
        fmul fr15,fr0
        fadd fr0,fr12
        mov.l @(12,r2),r0
        shlr8 r0
        extu.b r0,r0
        add #-128,r0
        lds r0,fpul
        float fpul,fr0
        fmul fr15,fr0
        fadd fr0,fr13
nobody: mov.l Loff,r0               ; the voice is told whenever, and only listens to what is new
        mov #-1,r1
        cmp/eq r5,r1
        bt silent
        mov.l Lon,r0
silent: mov.l Lvoice,r1
        mov.l r0,@r1
        fcmp/gt fr12,fr8            ; it stays in the picture
        bf/s far
        nop
        fmov fr8,fr12
far:    fcmp/gt fr9,fr12
        bf/s high
        nop
        fmov fr9,fr12
high:   fcmp/gt fr13,fr10
        bf/s low
        nop
        fmov fr10,fr13
low:    fcmp/gt fr11,fr13
        bf/s inside
        nop
        fmov fr11,fr13
inside: mov.l Lshape,r1             ; its corners
        mov.l Lplane,r2
        mov #6,r3
corner: fmov.s @r1+,fr0
        fmov.s @r1+,fr1
        fadd fr12,fr0
        fadd fr13,fr1
        mov.l @r1+,r4               ; how dark it is there
        mov r5,r0
        tst r4,r4
        bt/s lit
        nop
        sub r4,r0
lit:    mov.l r0,@(24,r2)
        add #4,r2
        fmov.s fr0,@r2
        add #4,r2
        fmov.s fr1,@r2
        dt r3
        bf/s corner
        add #24,r2
        mov.l Linit,r1              ; all that is to be seen
        mov.l Ltop,r0
        mov.l r0,@r1
        mov.l Lqueue,r1
        mov.l Llist,r2
        mov.l Lcount,r4
again:  mov #8,r3
        mov r1,r6
words:  mov.l @r2+,r0
        mov.l r0,@r6
        dt r3
        bf/s words
        add #4,r6
        pref @r1
        dt r4
        bf/s again
        add #32,r1
        mov.l Lrender,r1
        mov #1,r0
        mov.l r0,@r1
        bra frame
        nop
        .align 4
Lqacr:  .long 0xFF000038
Lmaple: .long 0xA05F6C00
Lask:   .long ask
Lnumbers: .long numbers
Lhappened: .long 0xA05F6900
Lanswer: .long answer
Lred:   .long 0xFFFF6A50
Lshape: .long shape
Lplane: .long plane
Linit:  .long 0xA05F8144
Ltop:   .long 0x80000000
Lqueue: .long 0xE0000000
Llist:  .long list
Lcount: .long 28                  ; of 32 bytes each
Lrender: .long 0xA05F8014
Lwave:  .long 0xA0810000
Lup:    .long 0x18001800
Ldown:  .long 0xE800E800
Lvoice: .long 0xA0700000
Lsettings: .long settings
Lloud:  .long 0xA0702800
Lon:    .long 0xC201
Loff:   .long 0x8201
settings: .long 0 0 32 31 0x3C14 0x7000 0x8000 0 0xF00 0x20
numbers: .float 200 230 5 0.05 40 600 40 420
; Two wings and the fold between: three corners each of two strips; how dark.
shape:  .float 60 0
        .long 0
        .float -50 -34
        .long 0
        .float -34 0
        .long 0x00202020
        .float 60 0
        .long 0
        .float -34 0
        .long 0x00484848
        .float -50 26
        .long 0x00303030
        .align 32
ask:    .long 0x80000001 answer 0x01002009 0x01000000
        .align 32
answer: .space 128
; What is told: a strip begins with 80, 82 for what is transparent; its corners with E0, the last with F0.
list:   .long 0x80000002 0xC0000000 0 0 0 0 0 0
        .long 0xE0000000
        .float 0 0 0.01 0 0
        .long 0xFF1B4C9C 0
        .long 0xE0000000
        .float 640 0 0.01 0 0
        .long 0xFF2A62B8 0
        .long 0xE0000000
        .float 0 300 0.01 0 0
        .long 0xFFF7C58A 0
        .long 0xF0000000
        .float 640 300 0.01 0 0
        .long 0xFFFFE2A8 0
        .long 0x80000002 0xC0000000 0 0 0 0 0 0
        .long 0xE0000000
        .float 0 300 0.01 0 0
        .long 0xFF3E8FA8 0
        .long 0xE0000000
        .float 640 300 0.01 0 0
        .long 0xFF56A9BE 0
        .long 0xE0000000
        .float 0 480 0.01 0 0
        .long 0xFF0A2540 0
        .long 0xF0000000
        .float 640 480 0.01 0 0
        .long 0xFF0E3355 0
        .long 0x80000002 0xC0000000 0 0 0 0 0 0
plane:  .long 0xE0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0xE0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0xF0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0xE0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0xE0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0xF0000000
        .float 0 0 0.3 0 0
        .long 0 0
        .long 0 0 0 0 0 0 0 0
; The panes, which nobody has sorted.
        .long 0x82000000 0xC0000000 0x94100000 0 0 0 0 0
        .long 0xE0000000
        .float 260 110 0.5 0 0
        .long 0x8070E0FF 0
        .long 0xE0000000
        .float 260 390 0.5 0 0
        .long 0x8070E0FF 0
        .long 0xE0000000
        .float 520 80 0.15 0 0
        .long 0x8070E0FF 0
        .long 0xF0000000
        .float 520 420 0.15 0 0
        .long 0x8070E0FF 0
        .long 0xE0000000
        .float 330 80 0.15 0 0
        .long 0x80FF70C0 0
        .long 0xE0000000
        .float 330 420 0.15 0 0
        .long 0x80FF70C0 0
        .long 0xE0000000
        .float 590 110 0.5 0 0
        .long 0x80FF70C0 0
        .long 0xF0000000
        .float 590 390 0.5 0 0
        .long 0x80FF70C0 0
        .long 0 0 0 0 0 0 0 0
listend:
