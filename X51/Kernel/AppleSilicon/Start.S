// Where iBoot comes to, or m1n1 in its place: 2048 bytes into the image, which may be anywhere, in exception level 2 with
// translation off, and x0 at the boot arguments. The kernel is linked for one place, so it goes there first.
//
// A Mac tells nobody why it does not start. So there are squares at the top left of the display: one, this code runs;
// two, the kernel is at its place; three, it is in exception level 1. Then come letters.
#include "Translation.h"
#include "AppleM1.h"
#define KERNEL_BASE     0xFFFFFF8000000000
#define PHYSICAL(symbol) (symbol - KERNEL_BASE)

// Registers only Apple's processors have.
#define FAST_CALL_STATE     s3_5_c15_c1_1       // of calls between processors: 1 is one that waits
#define TIMER_INTERRUPTS    s3_5_c15_c1_3       // whether exception level 1's timers interrupt: 1 the virtual one, 2 the other
#define SLEEP_SETTINGS      s3_5_c15_c5_0
#define COUNTER_SETTINGS    s3_1_c15_c0_0       // of the performance counters
// Exception level 1's own registers as they are called in level 2, which on an M1 always has the host's view (E2H).
#define LEVEL1_SYSTEM_CONTROL s3_5_c1_c0_0
#define LEVEL1_COUNTER_CONTROL s3_5_c14_c1_0

    // The square with this number, white. x20 has the boot arguments. Uses x0 to x5.
    .macro showSquare number
    ldr     x0, [x20, #BOOT_GLASS_ADDRESS]
    cbz     x0, 9f
    ldr     x1, [x20, #BOOT_GLASS_ROW]
    add     x0, x0, x1, lsl #5
    add     x0, x0, #(\number * 256)
    mov     w2, #-1
    mov     x3, #32
7:  mov     x4, #0
8:  str     w2, [x0, x4]
    add     x4, x4, #4
    cmp     x4, #128
    b.lo    8b
    add     x0, x0, x1
    subs    x3, x3, #1
    b.ne    7b
    dsb     sy
9:
    .endm

    // What a fast processor has to be told before it is used: settings of its makers for faults in this one and for saving
    // power, as m1n1 has them (src/chickens, MIT license) for the last version of the M1's. Uses x0 and x1.
    .macro change register, set, clear
    mrs     x0, \register
    ldr     x1, =\clear
    bic     x0, x0, x1
    ldr     x1, =\set
    orr     x0, x0, x1
    msr     \register, x0
    .endm
    .macro prepareFast
    change  s3_0_c15_c0_0, 0x201010000000, 0x0
    change  s3_0_c15_c1_0, 0x1400000000000000, 0x40000000000000
    change  s3_0_c15_c3_0, 0x0, 0x8000100000000000
    change  s3_0_c15_c4_0, 0x22130000000800, 0x0
    change  s3_0_c15_c5_0, 0x2000000000000000, 0x0
    change  s3_0_c15_c6_0, 0x0, 0x3E0
    change  s3_0_c15_c7_0, 0x3110000, 0x0
    change  s3_0_c15_c9_0, 0x81000024000000, 0x0
    change  s3_0_c15_c11_0, 0x800000000008000, 0x0
    change  s3_0_c15_c14_0, 0xC000000000010000, 0x300000000002C000
    change  s3_0_c15_c15_0, 0x100000000, 0x0
    change  s3_0_c15_c15_2, 0x6900000000000000, 0x0
    change  s3_0_c15_c11_2, 0x2000000004000, 0x0
    change  s3_0_c15_c1_3, 0x0, 0x80000
    mov     x0, #2
    msr     s3_4_c15_c10_4, x0  // so that interrupts come
    change  s3_5_c15_c4_0, 0xC, 0
    isb
    .endm

    // And a slow one (src/chickens/icestorm.c there, the same license).
    .macro prepareSlow
    change  s3_0_c15_c4_1, 0x100000000800, 0x0
    change  s3_0_c15_c5_0, 0x2000000000000000, 0x0
    change  s3_0_c15_c9_1, 0x0, 0x20
    change  s3_0_c15_c10_1, 0x2000100000000, 0x0
    change  s3_0_c15_c1_2, 0x618000, 0x100
    mov     x0, #2
    msr     s3_4_c15_c10_4, x0
    change  s3_5_c15_c4_0, 0xC, 0
    isb
    .endm

    .section .header, "ax"
imageStart:
    b       start
    .balign 8
    .ascii  "X51 for the Apple M1"
    .org    START_FLAGS
    .globl  startFlags
startFlags:
    .quad   0
    .globl  slowPlace
slowPlace:
    .quad   0
    .quad   0                   // START_SLOW_MAILBOX
    .org    2048
    b       start

start:
    msr     daifset, #15
    mov     x20, x0
    adr     x21, imageStart     // where it is
    showSquare 1
    ldr     x1, [x21, #START_FLAGS]
    tbnz    x1, #1, 1f          // a trial: it is to start again if this does not get far
    ldr     x0, =WATCHDOG_ADDRESS
    str     wzr, [x0, #0x1C]    // or the Mac would start again after a while
1:  ldr     x0, =WATCHDOG_2_CONTROL
    str     wzr, [x0]

    // Is there room at the kernel's place? If not one square is all there is.
    ldr     x22, =PHYSICAL(imageStart)
    ldr     x0, [x20, #BOOT_END_OF_DATA]
    cmp     x0, x22
    b.hi    stop
    ldp     x0, x1, [x20, #BOOT_MEMORY_BASE]
    add     x0, x0, x1
    ldr     x1, =MEMORY_START + MEMORY_NEEDED
    cmp     x0, x1
    b.lo    stop

    // Nothing older of that place may be in the cache.
    ldr     x1, =PHYSICAL(kernelImageEnd)
    mov     x0, x22
1:  dc      ivac, x0
    add     x0, x0, #64
    cmp     x0, x1
    b.lo    1b
    dsb     sy

    ldr     x23, =PHYSICAL(boardZeroStart)
    mov     x0, x21
    mov     x1, x22
2:  ldp     x2, x3, [x0], #16
    stp     x2, x3, [x1], #16
    cmp     x1, x23
    b.lo    2b
    ldr     x1, =PHYSICAL(kernelImageEnd)
3:  stp     xzr, xzr, [x23], #16
    cmp     x23, x1
    b.lo    3b
    dsb     sy
    ic      iallu
    dsb     sy
    isb
    ldr     x0, =PHYSICAL(moved)
    br      x0

stop:
    wfe
    b       stop

moved:
    ldr     x1, =PHYSICAL(bootArguments)
    mov     x2, #0
4:  ldr     x3, [x20, x2]
    str     x3, [x1, x2]
    add     x2, x2, #8
    cmp     x2, #BOOT_BYTES
    b.lo    4b
    ldr     x0, =PHYSICAL(boardZeroStart)
    sub     x0, x0, x22         // what the file has of the kernel
    mov     x3, #(VOLUME_ALIGNMENT - 1)
    add     x0, x0, x3
    and     x0, x0, #~(VOLUME_ALIGNMENT - 1)
    add     x0, x0, x21
    ldr     x1, =PHYSICAL(volumeAddress)
    str     x0, [x1]
    ldr     x1, =PHYSICAL(slowPlace)
    ldr     x24, [x1]
    cbnz    x24, 4f             // another kernel was here before, and it waits there
    add     x24, x21, #START_SLOW_MAILBOX
    str     x24, [x1]
4:  dsb     sy
    showSquare 2
    mrs     x0, CurrentEL       // iBoot starts whom it starts in level 2
    cmp     x0, #(2 << 2)
    cset    w0, ne
    ldr     x1, =PHYSICAL(isGuest)
    str     w0, [x1]

    // iBoot starts a Mac on one of its slow processors. The first fast one goes on from here, and this one sleeps. If the
    // other does not come within a second, or somebody else has settled where it begins, X51 stays here.
    mrs     x0, mpidr_el1
    tbnz    x0, #8, chosen      // this is a fast one
    ldr     x1, =FAST_START_ADDRESS
    ldr     x2, =PHYSICAL(fastStart)
    str     x2, [x1]
    dsb     sy
    ldr     x3, [x1]
    and     x3, x3, #START_BITS
    cmp     x3, x2
    b.ne    chosen
    ldr     x1, =PROCESSORS_ADDRESS
    mov     w2, #(1 << 4)
    str     w2, [x1, #4]
    mov     w2, #1
    str     w2, [x1, #12]
    dsb     sy
    ldr     x1, =PHYSICAL(fastIsHere)
    mrs     x2, cntvct_el0
    mrs     x3, cntfrq_el0
    add     x3, x3, x2
5:  ldr     w0, [x1]
    cbnz    w0, leave
    isb
    mrs     x2, cntvct_el0
    cmp     x2, x3
    b.lo    5b
    mov     w0, #1
    str     w0, [x1, #4]        // slowGoesOn
    dsb     sy
    b       chosen
leave:                          // it sleeps in the image as it was loaded: another kernel may come to this place
    add     x0, x21, #(sleep - imageStart)
    br      x0

chosen:
    mov     x19, #0             // X51's own number for it
prepared:
    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.ne    level1

    // What a loader may have left: calls and counters that interrupt.
    mov     x0, #1
    msr     FAST_CALL_STATE, x0
    mrs     x0, COUNTER_SETTINGS
    bic     x0, x0, #0xF00
    msr     COUNTER_SETTINGS, x0
    // Interrupts come, and a processor that waits for one keeps its registers and stays on.
    mrs     x0, SLEEP_SETTINGS
    and     x0, x0, #~(0xF << 20)
    and     x0, x0, #~(3 << 24)
    and     x0, x0, #~1
    orr     x0, x0, #(2 << 24)
    msr     SLEEP_SETTINGS, x0
    mov     x0, #1
    msr     TIMER_INTERRUPTS, x0

    // Exception level 1 is 64 bits wide, nothing it does is caught, and interrupts go there. Registers of level 2 have
    // the host's layout from then on.
    ldr     x0, =(1 << 34 | 1 << 31 | 3 << 40)
    msr     hcr_el2, x0
    isb
    mov     x0, #(3 << 10)      // it may read the counters and set the timers
    msr     cnthctl_el2, x0
    msr     cntvoff_el2, xzr
    mov     x0, #(3 << 20)      // and use floating point
    msr     cptr_el2, x0
    msr     hstr_el2, xzr
    msr     vttbr_el2, xzr
    mrs     x0, midr_el1
    msr     vpidr_el2, x0
    mrs     x0, mpidr_el1
    msr     vmpidr_el2, x0
    ldr     x0, =0x30D00800     // translation and caches off
    msr     LEVEL1_SYSTEM_CONTROL, x0
    msr     LEVEL1_COUNTER_CONTROL, xzr
    ldr     x0, =PHYSICAL(level2Vectors)        // handOver comes back to this level
    msr     vbar_el2, x0
    mov     x0, #0x3C5          // exception level 1, its own stack, no interrupts
    msr     spsr_el2, x0
    adr     x0, level1
    msr     elr_el2, x0
    isb
    eret

level1:
    cbnz    x19, 6f
    showSquare 3
6:

    // Every address leads to itself, for as long as the kernel is not at its own.
    ldr     x0, =MEMORY_ATTRIBUTES
    msr     mair_el1, x0
    ldr     x0, =TRANSLATION_CONTROL | TRANSLATION_CONTROL_NO_KERNEL
    msr     tcr_el1, x0
    ldr     x0, =PHYSICAL(kernelLevel1)
    msr     ttbr0_el1, x0
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    ldr     x0, =SYSTEM_CONTROL
    msr     sctlr_el1, x0
    isb
    ldr     x0, =PHYSICAL(kernelStart)
    ldr     x1, =PHYSICAL(kernelOtherStart)
    cmp     x19, #0
    csel    x0, x0, x1, eq
    br      x0

sleep:                          // x24: where it is told to go on. Nothing here may depend on where this is
    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.ne    6f
    mrs     x0, SLEEP_SETTINGS  // it stays on, so that it never begins anew
    and     x0, x0, #~(3 << 24)
    orr     x0, x0, #(2 << 24)
    msr     SLEEP_SETTINGS, x0
    isb
6:  ldr     x0, [x24]           // once the kernel runs it can use this one, too
    cbnz    x0, 7f
    wfe
    b       6b
7:  br      x0
    .ltorg

    // Another kernel in this one's place: x0 its image, x1 the boot arguments. As iBoot would start it, or as a hypervisor.
    .globl  handOver
handOver:
    msr     daifset, #15
    msr     cntv_ctl_el0, xzr
    mov     x16, x0
    mov     x20, x1
    ldr     x2, =PHYSICAL(kernelLevel1)         // every address leads to itself again
    msr     ttbr0_el1, x2
    ldr     x2, =TRANSLATION_CONTROL
    msr     tcr_el1, x2
    isb
    tlbi    vmalle1
    dsb     sy
    isb
    ldr     x2, =PHYSICAL(1f)
    br      x2
1:  ldr     x2, =0x30D00800     // translation and caches off
    msr     sctlr_el1, x2
    isb
    ic      iallu
    tlbi    vmalle1
    dsb     sy
    isb
    mov     x0, x20
    ldr     x1, =PHYSICAL(isGuest)
    ldr     w1, [x1]
    cbnz    w1, 2f
    hvc     #0                  // and on in level 2, below
2:  br      x16
    .ltorg

    .balign 2048
level2Vectors:
    .rept   8
    b       .
    .balign 128
    .endr
    msr     vbar_el2, xzr       // as it was: this place is the other's now
    ic      iallu
    dsb     sy
    isb
    br      x16
    .balign 128
    .rept   7
    b       .
    .balign 128
    .endr

    .balign 4096                // it can only begin at a page
fastStart:
    msr     daifset, #15
    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.ne    7f                  // under a hypervisor, which has done this
    prepareFast
7:  ldr     x20, =PHYSICAL(bootArguments)
    ldr     x1, =PHYSICAL(slowPlace)
    ldr     x24, [x1]
    ldr     x1, =PHYSICAL(fastIsHere)
    ldr     w0, [x1, #4]
    cbnz    w0, sleep           // too late
    mov     w0, #1
    str     w0, [x1]
    dsb     sy
    ic      iallu
    dsb     sy
    isb
    b       chosen
    .ltorg

    .balign 4096
    .globl  otherStart
otherStart:                     // all after it, when the kernel runs
    msr     daifset, #15
    mrs     x0, CurrentEL
    cmp     x0, #(2 << 2)
    b.ne    8f
    mrs     x0, mpidr_el1
    tbz     x0, #8, 10f
    prepareFast
    b       8f
10: prepareSlow
8:  mrs     x0, mpidr_el1
    and     x19, x0, #0xFF
    tbnz    x0, #8, 11f
    add     x19, x19, #4        // the slow ones are numbered after the fast
11:
    ic      iallu
    dsb     sy
    isb
    b       prepared
    .ltorg

    .bss
    .balign 8
    .globl  bootArguments
bootArguments:
    .space  BOOT_BYTES
    .globl  volumeAddress
volumeAddress:
    .space  8
fastIsHere:
    .space  4
slowGoesOn:                     // right behind it
    .space  4
    .globl  isGuest
isGuest:                        // a hypervisor is below: m1n1's
    .space  4

    .data
    .balign 4096
    .globl  kernelLevel1
kernelLevel1:                   // a gigabyte each, from KERNEL_BASE, which is physical 0; MemorySize.c adds the rest of memory
    .fill   DEVICES_START >> 30, 8, 0
    .quad   DEVICES_START + BLOCK_BOARD
    .quad   DEVICES_START + 0x40000000 + BLOCK_BOARD    // with the drive
    .fill   (WIRES_START >> 30) - (DEVICES_START >> 30) - 2, 8, 0
    .quad   WIRES_START + BLOCK_BOARD
    .fill   (FAR_CHIPS_START >> 30) - (WIRES_START >> 30) - 1, 8, 0
    .quad   FAR_CHIPS_START + BLOCK_PCI
    .fill   (PCI_DEVICES_START >> 30) - (FAR_CHIPS_START >> 30) - 1, 8, 0
    .quad   PCI_DEVICES_START + BLOCK_BOARD
    .quad   PCI_CHIPS_START + BLOCK_PCI
    .fill   (MEMORY_BEGIN >> 30) - (PCI_CHIPS_START >> 30) - 1, 8, 0
    .quad   PHYSICAL(kernelLevel2First) + DESCRIPTOR_TABLE
    .fill   512 - (MEMORY_BEGIN >> 30) - 1, 8, 0
    .globl  kernelLevel2First
kernelLevel2First:              // two megabytes each: from MEMORY_START to the end of the first gigabyte
    .fill   (MEMORY_START - MEMORY_BEGIN) >> 21, 8, 0
    .set    address, MEMORY_START
    .rept   512 - ((MEMORY_START - MEMORY_BEGIN) >> 21)
    .quad   address + BLOCK_MEMORY
    .set    address, address + 0x200000
    .endr
