// The Mach5 board, as software sees it. Every register is a 32-bit word; the machine's side
// of these numbers is in Sources/Mach5Core/Board.
#ifndef MACH5_BOARD_H
#define MACH5_BOARD_H

#include <stdint.h>

#define KEYSTONE_BASE       0xF0000000u
#define KEYSTONE_IDENTIFIER         0x00    // 'MCH5'
#define KEYSTONE_REVISION           0x04
#define KEYSTONE_MEMORY_SIZE        0x08
#define KEYSTONE_TIME_BASE_HERTZ    0x0C
#define KEYSTONE_CORE_MEGAHERTZ     0x10    // 0: not known
#define KEYSTONE_WALL_CLOCK         0x14    // seconds since 1970
#define KEYSTONE_CLOCK_OFFSET       0x18    // how many seconds the wall clock is ahead of universal time, signed
#define KEYSTONE_POWER              0x1C
#define KEYSTONE_RANDOM             0x20    // another number each time, which nobody can guess
#define KEYSTONE_START_HOLD         0x24    // milliseconds for which what is said while starting should stay to be
                                            // read; 0: nobody looks at the display
#define KEYSTONE_PROCESSOR_COUNT    0x28    // how many processors the computer has
#define KEYSTONE_START_PROCESSORS   0x2C    // those after the first wait: writing an address starts them in the boot ROM,
                                            // which sends each there, translating as the first was sent to the kernel,
                                            // with its number in x19
#define KEYSTONE_MORE_MEMORY_SIZE   0x30    // what there is besides KEYSTONE_MEMORY_SIZE, from KEYSTONE_MORE_MEMORY on. The
                                            // board's devices know it by the addresses that follow video memory
#define KEYSTONE_MORE_MEMORY        0x100000000u
#define KEYSTONE_IDENTIFIER_VALUE   0x4D434835u
#define KEYSTONE_POWER_OFF          0x4F464621u
#define KEYSTONE_RESTART            0x52534554u

#define SIGNAL_ROUTER_BASE  0xF0001000u
#define SIGNAL_PENDING              0x00
#define SIGNAL_ENABLED              0x04
#define SIGNAL_ACTIVE               0x08
#define SIGNAL_TIMER_SET            0x0C    // Arm64: writing says that the timer has been set again
#define SIGNAL_CALL                 0x10    // writing a processor's number interrupts that one
#define SIGNAL_CALL_TAKEN           0x14    // writing says that the writing processor has seen that it was called
// With several processors the devices' lines go to the first; the timer and the call are each one's own, and
// each reads its own SIGNAL_ACTIVE.
#define SIGNAL_CONSOLE              0x1
#define SIGNAL_STORAGE              0x2
#define SIGNAL_DISPLAY              0x4
#define SIGNAL_INPUT                0x8
#define SIGNAL_PORTHOLE             0x10
#define SIGNAL_TIMER                0x20    // Arm64: the processor's own timer, always enabled
#define SIGNAL_ETHERNET             0x40
#define SIGNAL_FACET                0x80
#define SIGNAL_CALLED               0x100   // by another processor

#define CONSOLE_BASE        0xF0002000u
#define CONSOLE_TRANSMIT            0x00
#define CONSOLE_RECEIVE             0x04    // reading takes the byte
#define CONSOLE_STATUS              0x08    // 1: a byte is waiting
#define CONSOLE_INTERRUPT_ENABLE    0x0C

#define VAULT_BASE          0xF0003000u
#define VAULT_PRESENT               0x00
#define VAULT_BLOCK_SIZE            0x04
#define VAULT_BLOCK_COUNT           0x08
#define VAULT_BLOCK_NUMBER          0x0C
#define VAULT_TRANSFER_COUNT        0x10
#define VAULT_MEMORY_ADDRESS        0x14
#define VAULT_COMMAND               0x18
#define VAULT_STATUS                0x1C
#define VAULT_INTERRUPT_ENABLE      0x20
#define VAULT_READ_ONLY             0x24
#define VAULT_COMMAND_READ          1
#define VAULT_COMMAND_WRITE         2
#define VAULT_COMMAND_FLUSH         3
#define VAULT_STATUS_BUSY           1
#define VAULT_STATUS_FINISHED       2       // writing 1 clears it, and so for failed
#define VAULT_STATUS_FAILED         4

#define PRISM_BASE          0xF0004000u
#define PRISM_WIDTH                 0x00
#define PRISM_HEIGHT                0x04
#define PRISM_BYTES_PER_ROW         0x08
#define PRISM_FRAME_ADDRESS         0x0C    // taken up at the next frame
#define PRISM_ENABLE                0x10
#define PRISM_INTERRUPT_CAUSES      0x14    // writing 1 clears
#define PRISM_INTERRUPT_ENABLE      0x18
#define PRISM_FRAME_COUNT           0x1C
#define PRISM_POINTER_X             0x20
#define PRISM_POINTER_Y             0x24
#define PRISM_POINTER_HOT_SPOT      0x28    // x in the high half, y in the low
#define PRISM_POINTER_IMAGE         0x2C    // PRISM_POINTER_SIZE squared pixels
#define PRISM_POINTER_ENABLE        0x30
#define PRISM_SIZE_NUMBER           0x34    // which size is used; taken up at the next frame
#define PRISM_SIZE_COUNT            0x38
#define PRISM_POINTER_SIZE          0x3C    // 32 or 64
#define PRISM_SIZES                 0x80    // one register each: width in the high half, height in the low;
                                            // the top bit: meant for two pixels to a point
#define PRISM_DRAW_LIST             0x40
#define PRISM_DRAW_COUNT            0x44    // writing draws that many commands
#define PRISM_DRAW_FAILURES         0x48
#define PRISM_MEMORY_ADDRESS        0x4C    // video memory: where it begins, and how much there is
#define PRISM_MEMORY_SIZE           0x50
#define PRISM_DRAW_APART            0x54    // writing begins to draw that many commands, of which the memory is free at once; reading: how many such lists are done
#define PRISM_CAUSE_FRAME_START     1
#define PRISM_CAUSE_DRAWING_DONE    2
#define PRISM_CAUSE_APART_DONE      4       // a list drawn apart

#define TOUCH_BASE          0xF0005000u
#define TOUCH_EVENT_COUNT           0x00
#define TOUCH_EVENT_KIND_AND_CODE   0x04
#define TOUCH_EVENT_VALUE           0x08
#define TOUCH_NEXT_EVENT            0x0C    // writing drops the first event
#define TOUCH_INTERRUPT_ENABLE      0x10
#define TOUCH_CONTROLLERS           0x100   // which places have a game controller: a bit for each
#define TOUCH_CONTROLLER            0x104   // writing chooses one of them, and keeps it as it is now for reading at the next
#define TOUCH_RUMBLE_NUMBER         0x108   // struct X51Rumble: which one; how strongly, low and 65536 times high; and how long, which begins it
#define TOUCH_RUMBLE_STRENGTH       0x10C
#define TOUCH_RUMBLE_TIME           0x110
#define TOUCH_CONTROLLER_WORDS      0x180   // struct X51Controller (X51Controllers.h), word by word; of its name the first letter is in the lowest bits

#define PORTHOLE_BASE       0xF0006000u
#define PORTHOLE_PRESENT            0x00
#define PORTHOLE_MESSAGE_ADDRESS    0x04    // the 4 KB block messages go through
#define PORTHOLE_OPEN               0x08    // writing a view's number opens, closes, ...
#define PORTHOLE_CLOSE              0x0C
#define PORTHOLE_SEND               0x10    // hands the block to the view
#define PORTHOLE_RECEIVE            0x14    // puts the view's next message in the block
#define PORTHOLE_RECEIVED           0x18    // 1 if there was one
#define PORTHOLE_WAITING            0x1C    // a bit for every view with messages
#define PORTHOLE_INTERRUPT_CAUSES   0x20    // 1: a message came; writing 1 clears
#define PORTHOLE_INTERRUPT_ENABLE   0x24
#define PORTHOLE_VIEW_COUNT         16u

#define CHIME_BASE          0xF0007000u
#define CHIME_SAMPLES_ADDRESS       0x00    // 16 bits each, one channel, 22050 a second
#define CHIME_SAMPLE_COUNT          0x04    // writing takes that many and plays them in place of the sound before
#define CHIME_MORE_SAMPLES          0x08    // the same, but they go on where the ones before end, beside such a sound

#define CAUSEWAY_BASE       0xF0008000u
#define CAUSEWAY_PRESENT            0x00    // 1: there is a cable, for as long as the computer runs
#define CAUSEWAY_ADDRESS_HIGH       0x04    // the Ethernet address: its first two bytes, and the other four
#define CAUSEWAY_ADDRESS_LOW        0x08
#define CAUSEWAY_TRANSMIT_ADDRESS   0x0C
#define CAUSEWAY_TRANSMIT_LENGTH    0x10    // writing sends that many bytes, at once
#define CAUSEWAY_RECEIVE_ADDRESS    0x14    // room for 2048 bytes
#define CAUSEWAY_RECEIVE            0x18    // writing puts the next frame there; then its length, 0: none
#define CAUSEWAY_INTERRUPT_ENABLE   0x1C    // the line is up while frames are waiting

#define SATCHEL_BASE        0xF0009000u
#define SATCHEL_PRESENT             0x00
#define SATCHEL_BLOCK_ADDRESS       0x04    // SATCHEL_BLOCK_BYTES the text goes through
#define SATCHEL_OFFSET              0x08    // where in the text the block's bytes are
#define SATCHEL_RECEIVE             0x0C    // writing puts up to that many bytes there, from offset 0 on the
                                            // Mac's text of now; then how many there were, 0: the end
#define SATCHEL_SEND                0x10    // writing takes that many, at offset 0 of a new text
#define SATCHEL_FINISH              0x14    // what was sent becomes the Mac's text
#define SATCHEL_BLOCK_BYTES 65536u

#define FACET_BASE          0xF000A000u
#define FACET_PRESENT               0x00
#define FACET_RUN                   0x10    // writing the address of a FacetRun does what that says
#define FACET_CLOSE                 0x18    // writing the number of a context forgets all it had
#define FACET_DONE                  0x1C    // its line goes up when a run is done; writing takes it down
// What is to be done: commands and what belongs to them (Facet.h), of which so many bytes at the start are
// commands; more memory that results may go to (0 bytes: none); and the context. isBusy is 1 until it is done.
struct FacetRun { uint32_t workAddress, workBytes, commandBytes, aimAddress, aimBytes, context; volatile uint32_t isBusy, failed; uint32_t isLater, overAddress, overBytes; };
#define FACET_CONTEXT_COUNT 32u

#define ANTENNA_BASE        0xF000B000u
#define ANTENNA_PRESENT             0x00
#define ANTENNA_BLOCK_ADDRESS       0x04    // room for a struct X51Radio (X51System.h)
#define ANTENNA_READ                0x08    // writing puts one there, as things are now
#define ANTENNA_COMMAND             0x0C    // for joining, a struct X51RadioNetwork is in the block
#define ANTENNA_BUSY                0x10    // 1 until the command is done
#define ANTENNA_ERROR               0x14    // then what went wrong, an X51Error; 0: nothing
#define ANTENNA_COMMAND_LOOK        1
#define ANTENNA_COMMAND_JOIN        2
#define ANTENNA_COMMAND_LEAVE       3

// Where software finds the registers, if that is not at their own addresses.
#ifndef BOARD_ADDRESS_OFFSET
#define BOARD_ADDRESS_OFFSET 0
#endif

// Accesses to the board happen in the order they are written in.
#if defined(__aarch64__)
static inline uint32_t readBoardRegister(uint32_t base, uint32_t offset) {
    uint32_t value;
    // A plain load: the virtual machine is not told what one that also moves its pointer wants.
    __asm__ volatile("ldr %w0, [%1]; dsb sy" : "=r"(value) : "r"((uintptr_t)(base + offset) + BOARD_ADDRESS_OFFSET) : "memory");
    return value;
}
static inline void writeBoardRegister(uint32_t base, uint32_t offset, uint32_t value) {
    __asm__ volatile("dsb sy; str %w0, [%1]; dsb sy" :: "r"(value), "r"((uintptr_t)(base + offset) + BOARD_ADDRESS_OFFSET) : "memory");
}
#else
static inline uint32_t readBoardRegister(uint32_t base, uint32_t offset) {
    uint32_t value = *(volatile uint32_t *)((uintptr_t)(base + offset) + BOARD_ADDRESS_OFFSET);
    __asm__ volatile("eieio" ::: "memory");
    return value;
}
static inline void writeBoardRegister(uint32_t base, uint32_t offset, uint32_t value) {
    *(volatile uint32_t *)((uintptr_t)(base + offset) + BOARD_ADDRESS_OFFSET) = value;
    __asm__ volatile("eieio" ::: "memory");
}
#endif

#endif
