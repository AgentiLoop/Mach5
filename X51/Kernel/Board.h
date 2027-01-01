// What the kernel needs of the computer around the processor. Each kind of computer has a
// folder with these: Mach5, RaspberryPi, or AppleSilicon. The rest of the kernel knows no device's registers.
#ifndef X51_BOARD_H
#define X51_BOARD_H

#include <stdint.h>

typedef uintptr_t PhysicalAddress;

extern const char boardName[], boardHostName[];

uint32_t mainMemorySize(void);      // from MEMORY_START, which is address 0 unless the board says otherwise
// More of it further on: how many bytes, or 0. For what programs have; the kernel's own memory, which devices and the
// firmware may have to find, comes from the first.
uint64_t moreMemorySize(PhysicalAddress *start);
uint32_t addressForBoard(PhysicalAddress address);      // of memory, as draw lists have it, and what else is told to devices in 32 bits
// What pictures have, with ONE_MEMORY only first: parts, from the lowest on, all below 4 GB. 0: there are no more; none at all: no display.
int videoMemoryPart(uint32_t index, PhysicalAddress *start, PhysicalAddress *end);
uint32_t processorMegahertz(void);  // 0: not known
void readSerialNumber(uint32_t serial[2]);  // of this one computer; zeros: it has none
uint32_t wallClockSeconds(void);    // since 1970
int32_t clockOffset(void);          // how far that is ahead of universal time
int setUniversalClock(uint32_t seconds, uint32_t milliseconds, int32_t offset);     // 0 seconds: only the offset is another. An error if the computer has a clock of its own
int readRandomWord(uint32_t *word); // one that nobody can guess; 0: the board has no source of them, or none ready yet
// It is at least that late: a computer without a clock that goes on when it is off takes it from there.
void noteTime(uint32_t seconds);

void printByte(uint8_t byte);       // on the serial console; works from the start
// How long what was said while starting should stay to be read, before the desktop takes the display. 0: nobody looks.
uint32_t startHoldMilliseconds(void);
void prepareToPanic(void);          // what is printed next is the last there is: it should be seen
void endPanic(void) __attribute__((noreturn));  // it has all been printed
// Memory that nothing else uses and that still has what was in it after a restart, though not without power. NULL: there is none.
void *memoryOverRestart(uint32_t byteCount);
void settleMemoryOverRestart(uint32_t byteCount);   // what was written there is in the memory itself, not only in the cache
void initializeBoard(void);         // before there are processes
int prepareStorage(void);           // in the first process, which may sleep: finds the volume. 0 or an error
void handleDeviceInterrupt(void);
// The other processors, where the kernel can use them.
void startOtherProcessors(int isAsked);     // they come to otherProcessorMain. Not asked for, the board may think it too early
void prepareProcessorInterrupts(void);      // the calling one's own part of the controller
void interruptProcessor(uint32_t number);   // so that it comes to the kernel
void timerWasSet(void);             // the processor's own timer, for the next interrupt
void switchPower(uint32_t action) __attribute__((noreturn));

// Starting another kernel for once (X51UpdateOperation).
uint32_t startSectorCount(void);    // of what the firmware starts from; 0: this board has nothing like that
int transferStartSectors(uint32_t firstSector, uint32_t sectorCount, void *memory, int isWrite);
int prepareTrial(void);             // the next start is one. 0 or an error
int isTrialStart(uint32_t *secondsLeft);    // this start is one, and nobody has kept it yet
void keepTrial(void);

// For drivers that are loaded.
void setWallClock(uint32_t seconds);    // does nothing if the computer has a clock of its own
// 0 or an error. Without a handler: nobody wants the interrupt any more.
int handleBoardInterrupt(uint32_t number, void (*handler)(void *context), void *context);
int askBoardFirmware(uint32_t tag, uint32_t *values, uint32_t valueCount);     // the answer in their place; 0 or an error

// The display. A picture is rows of pixels in video memory: the bytes alpha, red, green, blue.
struct X51DisplaySizes;
struct X51DisplayWide;
struct X51PointerImage;
struct X51DrawCommand;
uint32_t readDisplaySizes(struct X51DisplaySizes *sizes);   // which it has now; a count of 0: no display
void showPicture(uintptr_t address, uint32_t bytesPerRow, uint32_t sizeNumber);    // until hidden, with what is drawn in it later
#ifdef APPLE_SILICON
int canShowWide(void);                       // there is a second monitor
int secondMonitorState(void);                // X51SecondDisplay
int readBrightness(void);                    // of a Thunderbolt display, 0 to 100, or an error: there is none that can be told
int setBrightness(uint32_t percent);         // also of one that comes later. 0 or an error
int showWidePicture(uintptr_t address, uint32_t bytesPerRow, const struct X51DisplayWide *wide);     // 0: it cannot; then what was shown stays
struct X51DisplayInformation;
int readMainPart(struct X51DisplayInformation *information, uint32_t *left, uint32_t *top);     // of a wide picture, and where in it that is. 0: none is shown
void keepPointerInSight(int *x, int *y);     // on one of the monitors
#endif
void hidePicture(void);
void readPointerRoom(int *width, int *height);  // how far the pointer can go: over all of the picture, of every monitor
int pictureIsStretched(void);       // to a glass of another size
int pictureCanFlip(void);           // whether the monitor can be sent another picture of that size in place of it, without a copy
typedef struct { uint32_t x, y, width, height, address, bytesPerRow; } DisplayPart;     // in pixels
int flipPicture(uintptr_t address, uint32_t bytesPerRow, const DisplayPart *parts, uint32_t partCount);     // from the next frame on, with these above it. 0: they are too many for it
int pictureIsLeaving(void);         // the one before is still on the monitor
void showPointer(const struct X51PointerImage *image);      // stays where it is
void hidePointer(void);
void movePointer(uint32_t x, uint32_t y);
void runDrawList(const struct X51DrawCommand *list, uint32_t commandCount);     // shares are addresses in it; done on return. Others may be in the kernel meanwhile
void runDrawListAsleep(const struct X51DrawCommand *list, uint32_t commandCount);       // the same for a thread that can sleep until it is done; the list is not needed after it sleeps
int helpWithDrawing(void);          // an idle processor does part of a list that others draw; 0: there was none
uint64_t nextFrameTime(void);       // 0: the board calls frameHasStarted
uint32_t frameCount(void);

// Ethernet: whole frames without their checksums, up to 1514 bytes.
int readEthernetAddress(uint8_t address[6]);        // 0: there is no Ethernet, and nothing below is called
void sendFrame(const uint8_t *frame, uint32_t length);  // which is the caller's again on return
uint32_t receiveFrame(uint8_t *frame);              // its length, 0: none is waiting. There is room for 2048 bytes
void listenForFrames(void);         // framesHaveArrived is called once there are any, at once if there are
int controlRadio(uint32_t operation, uintptr_t address);    // the X51Network...Radio operations

#ifdef APPLE_SILICON
int controlBluetooth(uint32_t operation, uintptr_t address);   // the X51Bluetooth... operations
#endif

// What boards hand to the rest (Devices.c, Display.c, Network.c).
void framesHaveArrived(void);
void cableHasChanged(int isPluggedIn, int isRadio);     // or the board's address; one that never says so has its cable plugged in
void frameHasStarted(void);
struct X51InputEvent;
void addInputEvent(uint32_t kind, uint32_t code, uint32_t value);
void inputWasAdded(void);

struct X51Controller;
void readBoardControllers(struct X51Controller *controllers);  // X51_CONTROLLER_LIMIT of them, as they are now; what is not there stays as it is given
struct X51Rumble;
void rumbleBoardController(const struct X51Rumble *rumble);

#endif
