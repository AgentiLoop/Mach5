// Where a Raspberry Pi's devices are. The Pi 5 is what X51 is for; the Pi 4 has the same kinds of
// device at other places, and QEMU, which has no Pi 5, can be one: the drivers are tested there.
// Addresses, interrupts and clocks are those of the boards' device trees.
#ifndef X51_PERIPHERALS_H
#define X51_PERIPHERALS_H

#if RASPBERRY_PI == 5
#define BOARD_NAME          "Raspberry Pi 5"
#define PERIPHERALS_GIGABYTE 65                 // the 1 GB the kernel maps for the devices in the main chip
#define CONSOLE_ADDRESS     0x107D001000        // the UART of the three-pin connector between the HDMI sockets
#define CONSOLE_CLOCK       9216000
#define INTERRUPTS_ADDRESS  0x107FFF9000        // GIC-400: the distributor; the processor's part follows
#define POWER_ADDRESS       0x107D200000
#define MAILBOX_ADDRESS     0x107C013880        // to the firmware
#define CARD_ADDRESS        0x1000FFF000        // the microSD slot
#define CARD_SETUP_ADDRESS  0x1000FFF400
#define CARD_CLOCK          200000000
#define CARD_PINS_ADDRESS   0x107D517C00        // GPIOs that are always on: 3 selects 1.8 V, 4 gives the card power
#define CARD_INTERRUPT      (32 + 273)
#define CONSOLE_INTERRUPT   (32 + 121)

#elif RASPBERRY_PI == 4
#define BOARD_NAME          "Raspberry Pi 4"
#define PERIPHERALS_GIGABYTE 3
#define CONSOLE_ADDRESS     0xFE201000
#define CONSOLE_CLOCK       48000000
#define INTERRUPTS_ADDRESS  0xFF841000
#define POWER_ADDRESS       0xFE100000
#define MAILBOX_ADDRESS     0xFE00B880
#define CARD_ADDRESS        0xFE300000          // where QEMU has the card; a real Pi 4 has it at 0xFE340000
#define CARD_CLOCK          100000000
#define CARD_INTERRUPT      (32 + 126)
#define CONSOLE_INTERRUPT   (32 + 121)

#else
#error RASPBERRY_PI is 4 or 5
#endif

#ifndef __ASSEMBLER__
#include "Kernel.h"

// Registers are 32 bits wide. Accesses happen in the order they are written in.
static inline uint32_t readDevice(PhysicalAddress address) {
    uint32_t value = *(volatile uint32_t *)kernelAddress(address);
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
}
static inline void writeDevice(PhysicalAddress address, uint32_t value) {
    __asm__ volatile("dsb sy" ::: "memory");
    *(volatile uint32_t *)kernelAddress(address) = value;
}

// Interrupts.c
typedef void (*InterruptHandler)(void);
void initializeInterrupts(void);
void handleInterrupt(uint32_t number, InterruptHandler handler);    // from now on

// Firmware.c
// Adds a tag with room for that many values, of which the first two are given; `message` is a page
// that began cleared. The place of its values, for the answer.
uint32_t addTag(uint32_t *message, uint32_t tag, uint32_t valueCount, uint32_t first, uint32_t second);
int askFirmware(uint32_t *message); // 0 or an error

// Display.c
void startDisplay(void);

// Card.c
void sleepMilliseconds(uint32_t milliseconds);
int startCard(void);                // 0 or an error
int transferSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite);     // of 512 bytes
#endif
#endif
