// The X51 kernel's own declarations.
//
// The kernel runs with interrupts off and gives up the processor only where it sleeps. Of
// several processors one at a time is in the kernel, while the others run programs. So code
// between two sleeps has the kernel to itself; after one it may be on another processor.
// Only while it draws a processor lets others in without a sleep (leaveKernel, Display.c).
#ifndef X51_KERNEL_H
#define X51_KERNEL_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include "Processor.h"
#include "Board.h"
#include "Strata.h"
#include "X51System.h"

// Addresses are as wide as the processor's; sizes and counts are 32 bits.
typedef uintptr_t UserAddress;          // in a program's memory

#define PAGE_SIZE 4096u
#define PAGE_MASK ((uintptr_t)PAGE_SIZE - 1)    // wide, so that its complement keeps all of an address
#define ROUND_UP_TO_PAGE(value) (((value) + PAGE_MASK) & ~PAGE_MASK)

#ifndef MEMORY_START
#define MEMORY_START 0      // where memory begins, and the kernel with it
#endif

static inline PhysicalAddress physicalAddress(const void *memory) { return (uintptr_t)memory - KERNEL_BASE; }
static inline void *kernelAddress(PhysicalAddress physical) { return (void *)(physical + KERNEL_BASE); }

// MARK: Support.c

void *memcpy(void *destination, const void *source, size_t count);
void *memmove(void *destination, const void *source, size_t count);
void *memset(void *destination, int value, size_t count);
int memcmp(const void *left, const void *right, size_t count);
size_t strlen(const char *text);
int strcmp(const char *left, const char *right);
void copyText(char *destination, const char *source, size_t capacity);
void kernelPrint(const char *format, ...) __attribute__((format(printf, 1, 2)));
int formatText(char *text, uint32_t capacity, const char *format, ...) __attribute__((format(printf, 3, 4)));     // the length
int readMessages(uint8_t *bytes, uint32_t capacity, uint32_t *position);    // the last the kernel has said; how many
void panic(const char *format, ...) __attribute__((noreturn, format(printf, 1, 2)));
// What the kernel had said when the last start ended with a panic, where in that the panic begins, and when it was. NULL: it did not.
const char *readKeptPanic(uint32_t *byteCount, uint32_t *start, uint32_t *seconds);
void forgetKeptPanic(void);

// MARK: Memory.c

extern uint64_t memorySize;
void initializeMemory(void);
uint32_t freePageCount(void);
uint32_t freeProgramPageCount(void);    // without what programs leave for pictures
// 2^order pages in a row, cleared, held once; NULL when there are none.
void *allocatePages(uint32_t order);
void *allocatePage(void);
void *allocateProgramPage(void);        // for what programs have: a computer may have memory only for that
// Exactly `count` pages in a row, cleared; given back all at once with the same count.
void *allocatePageRow(uint32_t count);
void *allocateProgramPageRow(uint32_t count);
void releasePageRow(void *pages, uint32_t count);
// Only with ONE_MEMORY. What the board has for pictures first, said once it has a display; then a row of pages, not cleared,
// to be given back as one. 0: there is none.
void addPictureMemory(PhysicalAddress start, PhysicalAddress end);
PhysicalAddress allocatePictureMemory(uint32_t count);
void holdPage(void *page);
// Gives up one hold; the pages are free when none is left.
void releasePages(void *pages, uint32_t order);
void releasePage(void *page);
uint32_t pageHoldCount(void *page);
uint32_t orderForBytes(uint32_t byteCount);
void *kernelAllocate(size_t byteCount);         // cleared
void kernelRelease(void *memory, size_t byteCount);

// Zeros in video memory, which the kernel itself may have no addresses for (Display.c).
void clearVideoMemory(PhysicalAddress physical, uint32_t pages);

// MARK: AddressSpace.c

#define USER_IMAGE_START    0x10000000u
#define USER_SHARE_START    0x30000000u  // room for the pictures of every window, in the window server, and for large things a heap has no room for
#define USER_SHARE_END      0x80000000u  // an address is never mistaken for an error
#define USER_STACK_TOP      0xB0000000u
#define USER_STACK_LIMIT    (8u << 20)
#define USER_ADDRESS_LIMIT  0xB0000000u
#define REGION_LIMIT 160
#define ENTRIES_PER_TABLE (PAGE_SIZE / sizeof(PhysicalAddress))      // a table is a page of entries
#define TABLE_COUNT (0xC0000000u / (ENTRIES_PER_TABLE * PAGE_SIZE))

typedef struct Share {
    uint32_t identifier, byteCount, holdCount;
    int32_t creator;            // the process it counts for
    enum X51ShareKind kind;
    PhysicalAddress physicalStart;
    uint32_t readerCount, isDrawnIn;    // by lists that are being drawn (Display.c)
    struct Share *next;
} Share;

typedef enum { RegionFree = 0, RegionPrivate, RegionShared } RegionKind;
typedef struct { RegionKind kind; UserAddress start, end; Share *share; } Region;

typedef struct AddressSpace {
    SpaceTranslation translation;   // what the processor has of it
    PhysicalAddress *tables[TABLE_COUNT];
    Region regions[REGION_LIMIT];
    UserAddress heapStart, heapEnd;
    uint32_t privatePageCount;
    int losesPages;             // a thread has given up memory that the kernel may be using for another
} AddressSpace;

AddressSpace *createAddressSpace(void);
AddressSpace *copyAddressSpace(AddressSpace *original);  // pages are shared until written to
void destroyAddressSpace(AddressSpace *space);
int addRegion(AddressSpace *space, RegionKind kind, UserAddress start, UserAddress end, Share *share);
// The page at a user address, made if the region allows it; NULL if nothing may be there.
void *pageForAddress(AddressSpace *space, UserAddress address, int forWriting); // of the program's own; not for shares
int handlePageFault(AddressSpace *space, UserAddress address, int isWrite);
// For the kernel itself, when a thread has taken away what it was using for another. 0: that is not why the page is missing.
int replaceLostPage(AddressSpace *space, UserAddress address);
int growHeap(AddressSpace *space, intptr_t difference, UserAddress *oldEnd);
int forgetMemory(AddressSpace *space, UserAddress address, uintptr_t byteCount);
int mapMemory(AddressSpace *space, uintptr_t byteCount, UserAddress *address);  // where shares are, too
int unmapMemory(AddressSpace *space, UserAddress address);
int createShare(uint32_t byteCount, uint32_t kind, Share **share);
uint32_t usedVideoBytes(void);
uint32_t videoMemorySize(void);         // 0: no display
Share *findShare(uint32_t identifier);
void holdShare(Share *share);
void releaseShare(Share *share);        // the memory goes with the last hold
// For drivers: one in main memory that the running program has mapped there, by the kernel's own address of it. NULL: it has none.
void *holdShareAt(const void *memory, uint32_t byteCount);
void releaseShareAt(void *held);
int mapShare(AddressSpace *space, Share *share, UserAddress *address);
int unmapShare(AddressSpace *space, UserAddress address);

// Checks that a program may use these bytes and makes them present, so that the kernel can
// then use the address itself. 0 or -X51ErrorBadAddress.
int prepareUserMemory(UserAddress address, uint32_t byteCount, int forWriting);
int copyToUser(UserAddress address, const void *source, uint32_t byteCount);
int copyFromUser(void *destination, UserAddress address, uint32_t byteCount);
int copyTextFromUser(char *destination, UserAddress address, uint32_t capacity); // the length

// MARK: Translation.c, the processor's own

void initializeTranslation(void);
int prepareTranslation(AddressSpace *space);        // 0 or an error
void discardTranslation(AddressSpace *space);       // before its tables go
void useAddressSpace(AddressSpace *space);
void useNoAddressSpace(void);   // so that the last one can go while another processor waits
// The space has a new table of entries, still empty.
void tableAdded(AddressSpace *space, uintptr_t tableIndex);
// The processor may use the entry for this address from now on, forgets what it knew of the
// address, or of all of the space's.
void installTranslation(AddressSpace *space, UserAddress address, PhysicalAddress entry);
void forgetTranslation(AddressSpace *space, UserAddress address);
void forgetTranslations(AddressSpace *space);

// MARK: Process.c

struct OpenFile;
typedef struct { StrataView view; uint32_t node; } Location;

// What processors run in turn. A process has one or more, which have all else of it together.
typedef struct Thread {
    struct Process *process;
    enum X51ProcessState state;
    uint8_t *kernelStack;
    uintptr_t savedStackPointer;
    TrapFrame *trapFrame;
    FloatingPointState floatingPoint;
    int usesFloatingPoint;
    uintptr_t threadPointer;    // the program's own, while it does not run
    const void *waitChannel;    // a user address: a word of the process (waitOnWord)
    int sleepIsInterruptible, wokenByTimeout;
    uint64_t wakeTime;          // time-base ticks; 0: no limit
    uint32_t pendingSignals;    // that it caused itself
    uint32_t heldSignals;       // whose handlers run now: the next one of the same kind waits for the end
    struct OpenFile *usedFile;  // which its system call holds, since another thread may close it
    uint64_t startedRunning;
    int keepsTime;              // it asked to go before those that do not
    struct Thread *nextThread;  // of the process
    struct Thread *nextReady;
} Thread;

typedef struct Process {
    int32_t identifier;
    struct Process *parent;
    int32_t processGroup;
    uint32_t user, group;
    char name[32];
    Thread *threads, *mainThread;   // the main one takes the process's signals
    uint32_t threadCount;
    int isEnding, isFinished;       // its threads are to end; they have, and the parent has yet to be told
    Thread *survivor;               // all others are to end; or NULL
    AddressSpace *addressSpace;
    struct OpenFile *files[X51_OPEN_FILE_LIMIT];
    uint8_t closesOnExecute[X51_OPEN_FILE_LIMIT];
    Location workingDirectory;
    struct Terminal *terminal;
    uint32_t pendingSignals;
    UserAddress signalHandlers[X51SignalLimit];
    UserAddress signalTrampoline;
    int32_t waitStatus;
    uint64_t processorTime;
    struct Process *nextProcess;    // all of them
} Process;

#define KERNEL_STACK_ORDER 2u
#define KERNEL_STACK_SIZE (PAGE_SIZE << KERNEL_STACK_ORDER)

extern Thread *currentThread;       // of the processor that is in the kernel
extern Process *currentProcess;     // which that is one of
extern Process *allProcesses;

void initializeProcesses(void);
void kernelWasTaken(void);      // by this processor, after another may have had it
void joinProcessors(void);      // this one runs processes from now on
uint32_t processorCount(void);
void wasBusyFor(uint64_t ticks);            // this one, though it has no thread to run
int processorIsIdle(uint32_t number);       // it has no thread to run, and none was meant for it; also without the kernel, where it may be another the next moment
void startFirstProcess(const char *path);
Process *startKernelProcess(const char *name, void (*body)(void));
void endKernelProcess(void) __attribute__((noreturn));  // the running one
void runIdleLoop(void) __attribute__((noreturn));
// Sleeps until `channel` is woken. 0; -X51ErrorInterrupted when a signal came first and the
// sleep may be interrupted; 1 when `wakeTime` (0: none) came first.
int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime);
void wakeSleepers(const void *channel);
void wakeExpiredSleepers(uint64_t now);
uint64_t nextWakeTime(void);    // of all who sleep; 0: nobody wants to be woken
void wakeAt(uint64_t time);     // somebody does, then
#ifndef FAST_PROCESSORS
#define FAST_PROCESSORS PROCESSOR_LIMIT      // they are all alike
#endif
static inline int processorIsSlow(uint32_t number) { return number >= FAST_PROCESSORS; }
enum Reschedule { RescheduleNot, RescheduleForWoken, RescheduleTurnIsOver };
void yieldProcessor(enum Reschedule reason);
void endTurn(void);             // of the running process
enum Reschedule requestedReschedule(void);
int forkProcess(void);
int executeProgram(const char *path, UserAddress arguments, UserAddress environment);
void exitProcess(int32_t waitStatus) __attribute__((noreturn));
int startThread(UserAddress entry, UserAddress stackPointer, UserAddress argument);
int endOwnThread(UserAddress address);      // the word there becomes 0, for whoever waits on it. An error: it is the main one
void endThreadIfAsked(void);                // on the way back to the program
int waitOnWord(UserAddress address, uint32_t value, int32_t timeoutMilliseconds);     // sleeps if that is there; 0, or an error
int wakeWaiters(UserAddress address, uint32_t most);                // how many there were
int waitForChild(int32_t identifier, UserAddress statusAddress, uint32_t options);
int sendSignal(int32_t identifier, uint32_t signalNumber);
void signalProcess(Process *process, uint32_t signalNumber);
void signalProcessGroup(int32_t processGroup, uint32_t signalNumber);
void deliverSignals(TrapFrame *frame);
void returnFromSignal(TrapFrame *frame);
int listProcesses(UserAddress address, uint32_t capacity);
int listProcessors(UserAddress address, uint32_t capacity);     // how many milliseconds each that runs programs was busy; how many those are

// MARK: Time and devices (Devices.c)

extern uint32_t timeBaseHertz;
uint64_t ticksFromMilliseconds(uint32_t milliseconds);
uint32_t uptimeMilliseconds(void);
void initializeDevices(void);
void handleTimerInterrupt(void);
void startProcessorTimer(void);     // each processor has its own
extern StrataDevice storageDevice;
int readInputEvents(UserAddress address, uint32_t byteCount, int isNonblocking);
int readControllers(UserAddress address, uint32_t byteCount);
int writeControllers(UserAddress address, uint32_t byteCount);
void stopRumbling(void);
int inputIsWaiting(void);
int readRandomBytes(uint8_t *bytes, uint32_t byteCount);    // how many, or an error; may sleep
uint32_t nextRandomNumber(void);                            // as good as it can be at once

// MARK: Display.c

void initializeDisplay(void);
int drawCommands(UserAddress address, uint32_t commandCount);
int controlDisplay(uint32_t operation, UserAddress argument);
void releaseDisplay(Process *process);
// How many whole rows of a surface lie inside a share this program has mapped; -1: not its.
int32_t surfaceRows(uint32_t shareIdentifier, uint32_t byteOffset, uint32_t bytesPerRow, uint32_t *address);

// MARK: The board's, besides what is in Board.h

// Blocks of the volume, STRATA_BLOCK_SIZE each. 0 or an error; they sleep.
int readBlocks(uint32_t firstBlock, uint32_t blockCount, void *memory);
int writeBlocks(uint32_t firstBlock, uint32_t blockCount, const void *memory);
int flushBlocks(void);
int openFacet(void);            // the number of a context that draws in space (Facet.h)
void closeFacet(uint32_t number);
int writeFacet(uint32_t number, UserAddress address, uint32_t byteCount);
int openWebView(void);          // its number
void closeWebView(uint32_t number);
int webViewIsWaiting(uint32_t number);
int readWebView(uint32_t number, UserAddress address, uint32_t byteCount, int isNonblocking);
int writeWebView(uint32_t number, UserAddress address, uint32_t byteCount);
int playSound(UserAddress address, uint32_t byteCount, int goesOn);     // goesOn: after the one before, not in its place
int readClipboard(UserAddress address, uint32_t byteCount, uint32_t offset);
int writeClipboard(UserAddress address, uint32_t byteCount, uint32_t offset);
void finishClipboard(void);     // all of it has been written

// MARK: Streams.c

#define BYTE_QUEUE_CAPACITY 16384u
typedef struct { uint8_t *bytes; uint32_t start, count; } ByteQueue;
int initializeQueue(ByteQueue *queue);
void destroyQueue(ByteQueue *queue);
uint32_t queueSpace(const ByteQueue *queue);
uint32_t putInQueue(ByteQueue *queue, const uint8_t *bytes, uint32_t count);
uint32_t takeFromQueue(ByteQueue *queue, uint8_t *bytes, uint32_t capacity);

typedef struct Pipe { ByteQueue queue; uint32_t readerCount, writerCount; } Pipe;
int createPipe(Pipe **pipe);
int readPipe(Pipe *pipe, uint8_t *bytes, uint32_t capacity, int isNonblocking);
int writePipe(Pipe *pipe, const uint8_t *bytes, uint32_t count, int isNonblocking);
void closePipeEnd(Pipe *pipe, int isWriter);

// Something a poller may be waiting for has changed: wake `channel` and every poller.
void notifyStream(const void *channel);
int pollDescriptors(UserAddress address, uint32_t entryCount, int32_t timeoutMilliseconds);

// MARK: Network.c

typedef struct Connection Connection;
void startNetwork(void);
int openConnection(uint32_t kind, uint32_t address, uint32_t port, int isNonblocking, Connection **connection);
void closeConnection(Connection *connection);
int readConnection(Connection *connection, uint8_t *bytes, uint32_t capacity, int isNonblocking);
int writeConnection(Connection *connection, const uint8_t *bytes, uint32_t count, int isNonblocking);
int connectionReadiness(const Connection *connection);
int controlNetwork(uint32_t operation, UserAddress argument);

// MARK: Terminal.c

typedef struct Terminal {
    struct X51TerminalSettings settings;
    ByteQueue input;                // ready to be read
    uint8_t line[1024];             // being typed
    uint32_t lineLength;
    uint32_t endOfFileCount;        // control-D with nothing typed
    Pipe *output;                   // to the program holding the other end; NULL: the console
    uint32_t holdCount;
    int isHungUp;
} Terminal;

extern Terminal consoleTerminal;
extern int consoleHasKeyboard;      // the board says so: the console is on the display, and the keyboard types at it
void typeKeyAtConsole(uint32_t usage, uint32_t modifiers);
void initializeTerminals(void);
int createTerminal(Terminal **terminal);
void releaseTerminal(Terminal *terminal);
void hangUpTerminal(Terminal *terminal);
void typeAtTerminal(Terminal *terminal, const uint8_t *bytes, uint32_t count);
int readTerminal(Terminal *terminal, uint8_t *bytes, uint32_t capacity, int isNonblocking);
int writeTerminal(Terminal *terminal, const uint8_t *bytes, uint32_t count, int isNonblocking);
int controlTerminal(Terminal *terminal, uint32_t operation, UserAddress argument);

// MARK: Files.c

typedef enum { FileVolumeNode, FileDevice, FilePipe, FileTerminal, FileTerminalController, FilePort, FileChannel, FileConnection } OpenFileKind;

typedef struct Port {
    char name[48];
    struct Channel *waiting[16];    // connected but not yet accepted
    uint32_t waitingCount;
    struct Port *next;
} Port;
// Two pipes between a pair of programs; end 0 reads pipes[0] and writes pipes[1].
typedef struct Channel { Pipe *pipes[2]; uint32_t endCount; } Channel;

typedef struct OpenFile {
    OpenFileKind kind;
    uint32_t holdCount, flags, offset;
    Location location;
    uint32_t unkeptDirectory;           // a file whose version is still to be kept, before the first
    char unkeptName[STRATA_LONGEST_NAME + 1];   // change, is this one in it; 0: it needs none
    uint32_t deviceNumber, webView, facet;
    Pipe *pipe;
    Terminal *terminal;
    Port *port;
    Channel *channel;
    uint32_t channelEnd;
    struct DriverDevice *driverDevice;
    Connection *connection;
} OpenFile;

void initializeFiles(void);
int fileFromDescriptor(int32_t descriptor, OpenFile **file);    // which stays until the system call is over
int findFile(int32_t descriptor, OpenFile **file);              // which stays until somebody sleeps
void releaseUsedFile(void);
void releaseFile(OpenFile *file);
int fileReadiness(OpenFile *file);
void closeAllFiles(Process *process);
int openVolumeNode(const char *path, Location *location, StrataNodeInformation *information);
int readVolumeNode(Location location, uint32_t offset, void *memory, uint32_t byteCount);
void holdNode(Location location);
void releaseNode(Location location);
int mayAccess(const StrataNodeInformation *information, uint32_t wantedPermissions);
void synchronizeVolume(void);
int keepNewSystem(void);            // the one before it is /System.old then

int openFile(UserAddress path, uint32_t flags, uint32_t permissions);
int closeDescriptor(int32_t descriptor);
int readDescriptor(int32_t descriptor, UserAddress address, uint32_t byteCount);
int writeDescriptor(int32_t descriptor, UserAddress address, uint32_t byteCount);
int seekDescriptor(int32_t descriptor, int32_t offset, uint32_t origin);
int duplicateDescriptor(int32_t descriptor, int32_t wantedDescriptor);
int openPipe(UserAddress descriptorsAddress);
int openTerminalPair(UserAddress descriptorsAddress);
int terminalControl(int32_t descriptor, uint32_t operation, UserAddress argument);
int publishPort(UserAddress name);
int connectPort(UserAddress name);
int acceptPort(int32_t descriptor, uint32_t flags);
int openConnectionFile(uint32_t kind, uint32_t address, uint32_t port, uint32_t flags);
int fileInformation(UserAddress path, UserAddress address, uint32_t followsLinks);
int descriptorInformation(int32_t descriptor, UserAddress address);
int readDirectory(int32_t descriptor, UserAddress address, uint32_t capacity);
int makeDirectory(UserAddress path, uint32_t permissions);
int removeName(UserAddress path, uint32_t expectsDirectory);
int renameFile(UserAddress fromPath, UserAddress toPath);
int linkFile(UserAddress existingPath, UserAddress newPath);
int makeSymbolicLink(UserAddress target, UserAddress path);
int readSymbolicLink(UserAddress path, UserAddress address, uint32_t capacity);
int setWorkingDirectory(UserAddress path);
int workingDirectory(UserAddress address, uint32_t capacity);
int resizeFile(int32_t descriptor, uint32_t size);
int setFilePermissions(UserAddress path, uint32_t permissions);
int setFileOwner(UserAddress path, uint32_t owner, uint32_t group);
int setFileModifiedTime(UserAddress path, uint32_t modifiedTime);
int getFileAttribute(UserAddress path, UserAddress name, UserAddress address, uint32_t capacity);
int setFileAttribute(UserAddress path, UserAddress name, UserAddress address, uint32_t byteCount);
int removeFileAttribute(UserAddress path, UserAddress name);
int listFileAttributes(UserAddress path, UserAddress address, uint32_t capacity);
int changeLayer(uint32_t operation, UserAddress name);
int layerAt(uint32_t index, UserAddress address);
int volumeInformation(UserAddress address);
int synchronize(void);
int verifyVolume(UserAddress address);
// A device's name in /dev, in place of one a driver left there.
int addDeviceNode(const char *name, uint32_t deviceNumber, uint32_t permissions);
void removeDeviceNode(const char *name, uint32_t deviceNumber);     // if it is still that device's

// MARK: Drivers.c

typedef struct DriverDevice DriverDevice;
int controlDriver(uint32_t operation, UserAddress first, UserAddress second);
int openDriverDevice(uint32_t number, DriverDevice **device);
void closeDriverDevice(DriverDevice *device);
int useDriverDevice(DriverDevice *device, UserAddress address, uint32_t byteCount, uint32_t *position, int isNonblocking, int isWrite);
int driverDeviceReadiness(const DriverDevice *device);
void nameDriver(uintptr_t address);     // says which driver has its code there, if one has

// MARK: SystemCalls.c

void handleSystemCall(TrapFrame *frame);
// A program did something it may not: it gets a signal.
void faultInProgram(TrapFrame *frame, uint32_t number, const char *what);
// Before every return to a program: others' turns, and its signals.
void prepareToLeaveKernel(TrapFrame *frame);

#endif
