// Where a Raspberry Pi's devices are. The Pi 5 is what X51 is for; the Pi 4 has the same kinds of
// device at other places, and QEMU, which has no Pi 5, can be one: the drivers are tested there.
// Addresses, interrupts and clocks are those of the boards' device trees.
#ifndef X51_PERIPHERALS_H
#define X51_PERIPHERALS_H

#ifdef APPLE_SILICON     // no Pi, but it draws and shows messages in the same way (Kernel/AppleSilicon)
#include "AppleM1.h"

#elif RASPBERRY_PI == 5
#define BOARD_NAME          "Raspberry Pi 5"
#define PERIPHERALS_GIGABYTE 65                 // the 1 GB the kernel maps for the devices in the main chip
#define CONSOLE_ADDRESS     0x107D001000        // the UART of the three-pin connector between the HDMI sockets
#define CONSOLE_CLOCK       9216000
#define INTERRUPTS_ADDRESS  0x107FFF9000        // GIC-400: the distributor; the processor's part follows
#define POWER_ADDRESS       0x107D200000
#define RANDOM_ADDRESS      0x107D208000        // the generator of random numbers, an RNG200
#define MAILBOX_ADDRESS     0x107C013880        // to the firmware
#define CARD_ADDRESS        0x1000FFF000        // the microSD slot
#define CARD_SETUP_ADDRESS  0x1000FFF400
#define CARD_CLOCK          200000000
#define CARD_PINS_ADDRESS   0x107D517C00        // GPIOs that are always on: 3 selects 1.8 V, 4 gives the card power
#define CARD_INTERRUPT      (32 + 273)
#define PCI_EXPRESS_ADDRESS 0x1000120000        // the link to RP1, the chip with the USB sockets
#define RP1_ADDRESS         0x1F00000000
#define USB_ADDRESSES       { RP1_ADDRESS + 0x200000, RP1_ADDRESS + 0x300000 }
#define ETHERNET_ADDRESS    (RP1_ADDRESS + 0x100000)
#define HAS_RADIO
#define RADIO_ADDRESS       0x1001100000        // a second card controller, with the Wi-Fi chip for a card
#define RADIO_SETUP_ADDRESS 0x1001100400
#define RADIO_CLOCK         200000000
#define USB_MEMORY_OFFSET   0x1000000000        // RP1 finds memory there
#define CONSOLE_INTERRUPT   (32 + 121)

#elif RASPBERRY_PI == 4
#define BOARD_NAME          "Raspberry Pi 4"
#define PERIPHERALS_GIGABYTE 3
#define CONSOLE_ADDRESS     0xFE201000
#define CONSOLE_CLOCK       48000000
#define INTERRUPTS_ADDRESS  0xFF841000
#define POWER_ADDRESS       0xFE100000
#define RANDOM_ADDRESS      0xFE104000          // QEMU has nothing there
#define MAILBOX_ADDRESS     0xFE00B880
#define CARD_ADDRESS        0xFE300000          // where QEMU has the card; a real Pi 4 has it at 0xFE340000
#define CARD_CLOCK          100000000
#define CARD_INTERRUPT      (32 + 126)
#define USB_DWC2_ADDRESS    0xFE980000          // all QEMU has; a real Pi 4's sockets are another chip's
#define USB_MEMORY_OFFSET   0xC0000000          // it finds memory there
#define CONSOLE_INTERRUPT   (32 + 121)

#elif RASPBERRY_PI == 0
// No Pi at all, but a Xilinx ZCU102, another computer QEMU can be: it has the Pi 5's kind of USB
// controller, twice, and of Ethernet, which QEMU's Pi 4 has not. Only for testing those.
#define BOARD_NAME          "USB test bench"
#define CONSOLE_ADDRESS     0xFF000000
#define CONSOLE_IS_CADENCE
#define INTERRUPTS_ADDRESS  0xF9010000
#define INTERRUPTS_PROCESSOR_PART 0xF9020000
#define CARD_ADDRESS        0xFF160000
#define CARD_CLOCK          100000000
#define CARD_INTERRUPT      (32 + 48)
#define CONSOLE_INTERRUPT   (32 + 21)
#define USB_ADDRESSES       { 0xFE200000, 0xFE300000 }
#define ETHERNET_ADDRESS    0xFF0B0000
#define HAS_RADIO                               // a made-up one, RadioBench.c
#define USB_MEMORY_OFFSET   0

#else
#error RASPBERRY_PI is 0, 4 or 5
#endif

// Memory that devices and the processor both write, not cached: the last of what the kernel maps.
#define SHARED_MEMORY_SIZE      0x200000
#ifdef APPLE_SILICON     // there it is cached: devices look into the caches
#define SHARED_MEMORY_ADDRESS   (MEMORY_START + 0x20000000 - SHARED_MEMORY_SIZE)
#else
#define SHARED_MEMORY_ADDRESS   (0x20000000 - SHARED_MEMORY_SIZE)
#endif
// Before it, what the next start should find: why this one ended (Support.c). A real Pi 5 keeps its memory over a restart.
#define KEPT_MEMORY_SIZE        0x8000
#define KEPT_MEMORY_ADDRESS     (SHARED_MEMORY_ADDRESS - KEPT_MEMORY_SIZE)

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
static inline uint64_t readDeviceWide(PhysicalAddress address) {
    uint64_t value = *(volatile uint64_t *)kernelAddress(address);
    __asm__ volatile("dsb sy" ::: "memory");
    return value;
}
static inline void writeDeviceWide(PhysicalAddress address, uint64_t value) {
    __asm__ volatile("dsb sy" ::: "memory");
    *(volatile uint64_t *)kernelAddress(address) = value;
}

// For a device that may not be there: 0 if nothing answers.
static inline int readDeviceSafely(PhysicalAddress address, uint32_t *value) { return readSafely(kernelAddress(address), value); }

// Interrupts.c
typedef void (*InterruptHandler)(void);
void initializeInterrupts(void);
void handleInterrupt(uint32_t number, InterruptHandler handler);    // from now on

// Firmware.c
// Adds a tag with room for that many values, of which the first two are given; `message` is a page
// that began cleared. The place of its values, for the answer.
uint32_t addTag(uint32_t *message, uint32_t tag, uint32_t valueCount, uint32_t first, uint32_t second);
int askFirmware(uint32_t *message); // 0 or an error

// MemorySize.c
PhysicalAddress endOfMoreVideo(void);   // what is between the first gigabyte and there is for pictures first
PhysicalAddress endOfPictures(void);    // none is behind that
void tellMemorySize(void);
void beginTrial(void);              // the device tree says that this start is one
void tendTrial(void);               // with every turn of the first processor

// Display.c
void startDisplay(void);
#if RASPBERRY_PI == 5
int answerForGlass(uint32_t tag, uint32_t *values, uint32_t valueCount);
#endif
void readGlassSize(uint32_t *width, uint32_t *height);
void clearGlass(void);
void putGrayOnGlass(uint32_t x, uint32_t y, uint8_t gray);
void putColorOnGlass(uint32_t x, uint32_t y, uint32_t color);  // 0xRRGGBB; only an M1 has it

// Helpers.c: idle processors help one that draws. All without the kernel.
typedef void (*BandWork)(void *context, int band);
void doBands(BandWork work, void *context, int count);  // all are done on return, some perhaps by others
void finishBands(void);             // the list is done: those who waited for more of it need not any longer

// Messages.c
void showMessage(uint8_t byte);     // on the monitor, if messages are shown there now
void startMessages(int isStart);    // with the last ones there were. At the start an M1 has X51's picture above them
void stopMessages(void);

// Usb.c
void startUsb(void);                // may sleep
#ifdef PCI_EXPRESS_ADDRESS
extern int rp1Answers;              // since startUsb
#endif

// Ethernet.c
void startEthernet(void);           // after startUsb, whose memory it uses
void sendEthernetFrame(const uint8_t *frame, uint32_t length);
uint32_t receiveEthernetFrame(uint8_t *frame);
void listenForEthernetFrames(void);

// Board.c: the network goes over the cable, or over the Wi-Fi if there is no cable.
enum { LinkNone = 0, LinkCable = 1, LinkRadio = 2 };
void linkHasChanged(uint32_t link, int isUp);
void readCableAddress(uint8_t address[6]);

// Card.c
void sleepMilliseconds(uint32_t milliseconds);
extern uint32_t cardSectorCount;    // 0: the card did not say
int startCard(void);                // 0 or an error
int transferSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite);     // of 512 bytes
#endif
#endif
