// Where an M1 Mac has its memory and devices, and what its iBoot tells whoever it starts. For C and assembly source.
// Only facts of the hardware are from others' work (Asahi Linux's documentation and device trees); no code is.
#ifndef X51_APPLE_M1_H
#define X51_APPLE_M1_H

#define BOARD_NAME          "Apple M1"

// Memory is from 32 GB on. What iBoot has put there (this image, its own data, the volume behind the image) is in the first
// part, which X51 leaves alone; the kernel moves itself behind that. The Makefile has the same number for the linker.
#define MEMORY_BEGIN        0x800000000
#define MEMORY_START        0x820000000         // what the kernel counts its pages from
#define MEMORY_NEEDED       0x40000000          // from there on, at least

#define DEVICES_START       0x200000000         // the gigabyte with all of the devices below; the drive is in the next
#define CONSOLE_ADDRESS     0x235200000         // UART 0, on the pins of a USB-C socket
#define CONSOLE_INTERRUPT   605
#define INTERRUPTS_ADDRESS  0x23B100000         // Apple's own controller, the first kind
#define WATCHDOG_ADDRESS    0x23D2B0000
#define WATCHDOG_2_CONTROL  0x23D2B8008         // of a second one
#define FAST_START_ADDRESS  0x211050000         // where the first of the fast processors, number 4, begins; the others' follow
#define FAST_START_STEP     0x100000
#define SLOW_START_ADDRESS  0x210050000         // the same of the slow ones, numbers 0 to 3
#define START_BITS          0xFFFFFFFF000       // of what is there; above them is which processor it is
#define FIRST_FAST          4                   // what the board calls that one; X51 counts from there, and the slow ones after the fast
#define PROCESSORS_ADDRESS  0x23B754000         // +4: a bit for each processor that interrupts may reach; +8 and +12: which slow and fast ones start
#define FAST_CLOCK_ADDRESS  0x211E20020         // of the fast processors together: which of the steps their clock is at
#define SLOW_CLOCK_ADDRESS  0x210E20020         // and of the slow ones
#define WIRES_START         0x380000000         // a gigabyte with what is behind the back left USB-C socket
#define FAR_CHIPS_START     0x480000000         // a gigabyte with the registers of chips in a Thunderbolt device
#define PCI_DEVICES_START   0x680000000         // a gigabyte with PCI Express's own registers, and one with those of chips behind it
#define PCI_CHIPS_START     0x6C0000000
#define USB_ADDRESSES       { PCI_CHIPS_START }
#define FAR_USB_LIMIT       2u                  // USB controllers in a Thunderbolt device: they come and go
#define USB_IS_PLAIN                            // nothing of the maker's around the controller
#define USB_SEES_MEMORY_AT  0x10000000          // where the controller finds SHARED_MEMORY_ADDRESS
#define USB_MEMORY_OFFSET   (USB_SEES_MEMORY_AT - SHARED_MEMORY_ADDRESS)
#define ETHERNET_ADDRESS    (PCI_CHIPS_START + 0x100000)
#define ETHERNET_SEES_MEMORY_AT 0x10000000      // where that chip finds what its driver shares with it
#define HAS_RADIO                               // Wi-Fi: a chip on PCI Express
#define RADIO_MEMORY        (PCI_CHIPS_START + 0x4000000)       // its own; up to 64 MB of it
#define RADIO_REGISTERS     (PCI_CHIPS_START + 0x8000000)
#define RADIO_SEES_MEMORY_AT 0x10000000         // where it finds what the driver shares with it
#define BLUETOOTH_REGISTERS (PCI_CHIPS_START + 0x9000000)       // the same chip's second half
#define BLUETOOTH_MEMORY    (PCI_CHIPS_START + 0xA000000)       // up to 16 MB
#define BLUETOOTH_SEES_MEMORY_AT 0x11000000

// What iBoot's boot arguments have at which byte. x0 has their address.
#define BOOT_VIRTUAL_BASE   8
#define BOOT_MEMORY_BASE    16
#define BOOT_MEMORY_SIZE    24
#define BOOT_END_OF_DATA    32                  // of everything iBoot has loaded
#define BOOT_GLASS_ADDRESS  40
#define BOOT_GLASS_ROW      56
#define BOOT_GLASS_WIDTH    64
#define BOOT_GLASS_HEIGHT   72
#define BOOT_GLASS_DEPTH    80
#define BOOT_BYTES          112

// ./m1.sh puts this before a volume, and both behind the kernel, at a multiple of so many bytes.
#define VOLUME_ALIGNMENT    0x4000
#define VOLUME_MARK         0x656D756C6F563135  // "51Volume"

// What the image's head has at these bytes, for whoever starts it.
#define START_FLAGS         32
#define START_SLOW_PLACE    40                  // where the slow processor the Mac began on waits to be told where to go; 0: nowhere yet
#define START_SLOW_MAILBOX  48                  // it waits for this one, in the image iBoot has loaded
#define START_IS_STARTER    1                   // ./m1boot.sh: it starts the kernel of the system on the drive, if there is one
#define START_IS_TRIAL      2                   // a kernel nobody has kept yet; the watchdog runs

#ifndef __ASSEMBLER__
#include <stdint.h>
typedef struct {
    uint16_t revision, version;
    uint64_t virtualBase, memoryBase, memorySize, endOfData;
    uint64_t glassAddress, glassIsUsed, glassBytesPerRow, glassWidth, glassHeight, glassDepth;
    uint32_t machine;
    uint64_t deviceTree;
    uint32_t deviceTreeBytes;
} BootArguments;
_Static_assert(sizeof(BootArguments) == BOOT_BYTES, "iBoot's layout");
extern BootArguments bootArguments;     // Start.S
extern int isGuest;                     // the same: a hypervisor runs this
extern uint64_t startFlags, slowPlace;  // the same
void handOver(uint64_t image, uint64_t arguments) __attribute__((noreturn));       // the same: another kernel begins. Physical addresses
extern uint64_t volumeAddress;          // where one would be behind the image

// MemorySize.c
void mapGlass(uint64_t start, uint64_t end);
void mapBesideMemory(uint64_t start, uint64_t end);     // what iBoot left where X51 has no memory of its own

// DeviceTree.c
int openDeviceTree(void);               // 0: there is none
const void *readDeviceTree(const char *path, const char *name, uint32_t *length);      // a node's property; NULL: it has none

// PciExpress.c
int reachUsbControllers(void);          // 0: they cannot be reached. May sleep
void tellUsbTranslation(void);
int reachEthernet(uint64_t memory, uint32_t byteCount);    // the same for the network's chip, which may use that memory and no other
uint32_t readEthernetHead(uint32_t offset);     // of what every PCI device has
void writeEthernetHead(uint32_t offset, uint32_t value);
void tellEthernetTranslation(void);

// The chips in a Thunderbolt device. openTunnel before Thunderbolt.c has opened the way to them, reachFarChips after it; both sleep
const char *openTunnel(void);           // NULL, or what went wrong
const char *reachFarChips(void);
void closeTunnel(void);                 // when nobody uses them any longer, which it waits for
uint64_t farUsbController(uint32_t index);      // where its registers are. 0: there is none, or it is gone
void holdFarUsb(int isHeld);            // the USB process does: closeTunnel waits

// Ethernet.c, which has what Peripherals.h says of it too
int hasEthernet(void);                  // 0: this Mac has no socket for a cable, or no driver for its chip

int reachRadio(uint64_t memory, uint32_t byteCount);     // the same for the Wi-Fi's chip, which may use that memory and no other
uint32_t readRadioHead(uint32_t offset);
void writeRadioHead(uint32_t offset, uint32_t value);
void tellRadioTranslation(void);
uint32_t radioLinkAge(void);            // another number each time the way to that chip was opened anew, which ends what its halves did; 0: it is not open
int reachBluetooth(uint64_t memory, uint32_t byteCount);       // the chip's other half, which begins anew. Sleeps
void writeBluetoothHead(uint32_t offset, uint32_t value);
uint32_t readBluetoothHead(uint32_t offset);

// Power.c: what the chip for the Mac's power switches
int giveRadioPower(void);               // 0: it does not. Sleeps

// Board.c
void startOtherKernel(uint8_t *image, uint32_t byteCount, int isTrial);      // in this one's place. The page before it is free, too
int readRadioOwnAddress(uint8_t address[6]);    // 0: this Mac has no Wi-Fi
void prepareNetwork(void);

// Monitor.c
int startMonitor(uint32_t leastWidth, uint32_t leastHeight);     // 0: there is none. Else the boot arguments say what it shows
uint64_t findGlassSeen(uint64_t glass, uint64_t *byteCount);     // where the display processor has the picture, and how much of it

// Sockets.c: the USB-C sockets
void startSockets(void);
int socketMayHaveScreen(void);          // behind Thunderbolt. 0: there is none, or nothing comes of it

// Wires.c: those of the back left one, and Thunderbolt. Both sleep
const char *giveWiresToThunderbolt(int isTurned);       // NULL, or what went wrong
void takeWiresBack(void);
int preparePictureClock(void);          // for a picture through Thunderbolt. 0: it does not run

// Thunderbolt.c: its controller, which needs those wires from its start to its end. All sleep
#define CABLE_IS_THERE      (1u << 0)
#define CABLE_IS_TURNED     (1u << 1)
#define CABLE_IS_ACTIVE     (1u << 2)
#define CABLE_LISTENS_BOTH_WAYS (1u << 3)
#define CABLE_IS_FAST       (1u << 4)           // 20 Gbit/s on each lane
#define CABLE_IS_THUNDERBOLT (1u << 10)         // 2 or 3; else USB4
const char *startThunderbolt(uint32_t cable);   // NULL, or what went wrong
const char *tendThunderbolt(void);              // the same, now and then
int deviceMayHaveScreen(void);                  // what is plugged in, as far as is known yet
int hurryPicture(void);                         // in between, every 20 ms: 0 when no screen is on its way
void stopThunderbolt(void);
const char *thunderboltName(void);              // of what is plugged in; NULL: nothing answers

// SecondMonitor.c: the one behind Thunderbolt, when its screen has been heard
void startSecondMonitor(void);
int secondMonitorListens(uint32_t way, uint32_t farPort);      // there is a screen, or its other half, behind that port: may the way to it be opened?
void tellSecondMonitor(uint32_t way);   // that it is there
int secondMonitorShows(void);            // it has a picture
typedef struct { uint64_t address; uint32_t width, height, bytesPerRow; } SecondGlass;
void secondMonitorTakes(uint32_t *width, uint32_t *height);     // the largest glass it can be given
int secondMonitorEnlarges(void);         // by itself, one that is smaller; else it has to be of that size
void giveSecondMonitor(const SecondGlass *glass);       // what it shows from now on; NULL: the same as the first
void loseSecondMonitor(void);           // it is gone. Afterwards Thunderbolt and its wires may be put to rest

// Gpu.c
void startGpu(void);

// FirstMonitor.c: the firmware of the HDMI monitor's, awake again
void startFirstMonitor(void);

// Sound.c: a Mac mini's loudspeaker, and monitors that play sound
void startSound(void);
void wakeSound(void);                   // something is different with a monitor's
#define SOUND_RATE          44100u
typedef struct {                        // DisplaySound.h, which changes the first three, and Sound.c, which changes the last
    volatile int isThere;               // the screen takes samples of so many bits, SOUND_RATE a second, of two channels
    volatile uint32_t bits;
    volatile int runs;
    volatile int isWanted;
} MonitorSound;
extern MonitorSound hdmiSound, thunderboltSound;

// UsbSound.c: the loudspeakers in a Thunderbolt display, which are a USB device
#define SPEAKER_PIECE       512u        // samples, SOUND_RATE a second, of 24 bits
extern volatile int speakerIsThere, speakerIsWanted;
int32_t *speakerTakes(void);            // where the next piece goes; NULL: not now
void givePieceToSpeaker(void);

// SoundHelper.c: what brings samples to a monitor. Only the process "sound" calls it, and may sleep there
#define HELPER_PIECES       8u
#define HELPER_PIECE_BYTES  4096u
const char *openHelper(uint32_t channel);       // NULL, or what went wrong
void *helperTakes(void);
void givePiece(uint32_t byteCount);
const char *helperTrouble(void);
void closeHelper(void);

// Nvme.c: the Mac's own drive. Blocks are of 4096 bytes; the results 0 or an error. All sleep.
void startDrive(void);
int driveIsReady(void);                 // waits until it is; 0: it will not be
void stopDrive(void);
void brightenForStart(void);            // Brightness.c
uint32_t driveBlockCount(void);
int readDrive(uint32_t firstBlock, uint32_t blockCount, void *memory);
void letDriveBeWritten(uint32_t firstBlock, uint32_t blockCount);      // only there. Before that, nowhere
int writeDrive(uint32_t firstBlock, uint32_t blockCount, const void *memory);
int flushDrive(void);                   // what was written stays when the power goes

// Volume.c
int takeRoom(void);                     // the largest part of the drive without a partition is X51's from the next start on

// What the kernel itself has the graphics chip draw: commands as in ChipDraw.h, 16 words each, one after the other into one picture.
// Only one thread at a time may do that, and it may sleep. After chipFails nothing more is drawn by it.
#define CHIP_COMMANDS (4 * 3276u)       // where rows are too short for the chip up to four are one, and each command that many
#define CHIP_MEMORY 0x2200000000ull      // where it has the pictures: this + what draw commands say; as in ChipDraw.h
#define CHIP_GLASS 0x2400000000ull
int chipDraws(void);                    // 0: it does not, or not yet
uint32_t *chipCommands(void);           // room for them; NULL: it failed
int chipDraw(uint64_t place, uint32_t bytesPerRow, uint32_t width, uint32_t height, uint32_t commandCount, int isAllNew);      // place: a multiple of 128. 0: it failed
int chipAwait(void);                    // until all of it is done. 0: it failed
// Kernel/Display.c: meanwhile no list is drawn, and what is shown stays
void takeDisplay(void);
void leaveDisplay(void);
void readGlassCounts(uint32_t *copies, uint32_t *met);      // Display.c: how often the glass was written, and how often where the monitor was reading
void countDrawing(int isByChip);        // for /dev/agxtimes
#endif
#endif
