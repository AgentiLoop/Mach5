@ For the ARM7: lets fast interrupts through and waits; each is taken back and counted at 0x40000.
        b start
        .space 0x18
        mov r8, #0x800000               @ 0x1C
        orr r8, r8, #0x2800
        mov r9, #0x40
        str r9, [r8, #0xA4]
        mov r9, #1
        str r9, [r8, #0x504]
        mov r9, #0x40000
        ldr r10, [r9]
        add r10, r10, #1
        str r10, [r9]
        subs pc, lr, #4
start:  mrs r0, cpsr
        bic r0, r0, #0x40
        msr cpsr_c, r0
waits:  b waits
