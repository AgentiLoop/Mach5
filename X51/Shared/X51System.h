// What programs and the X51 kernel agree on: call numbers, and the structures and flags
// the calls take. A call's number goes in r0 and its arguments in r3 ... r8; the result
// comes back in r3, negative for an error (X51Errors.h).
#ifndef X51_SYSTEM_H
#define X51_SYSTEM_H

#include <stdint.h>
#include "X51Errors.h"
#include "X51Controllers.h"

// A pixel in memory is the bytes alpha, red, green, blue on every processor, and numbers in the
// system's own files are big-endian. This turns such a word into the processor's, and back.
static inline uint32_t bigEndian(uint32_t word) {
#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
    return __builtin_bswap32(word);
#else
    return word;
#endif
}

enum X51Call {
    X51CallExit = 1, X51CallFork, X51CallExecute, X51CallWait, X51CallProcessIdentity,
    X51CallSendSignal, X51CallSetSignalAction, X51CallReturnFromSignal,
    X51CallSetIdentity, X51CallSetProcessGroup, X51CallListProcesses,
    X51CallOpen, X51CallClose, X51CallRead, X51CallWrite, X51CallSeek, X51CallDuplicate, X51CallPipe,
    X51CallFileInformation, X51CallDescriptorInformation, X51CallReadDirectory,
    X51CallMakeDirectory, X51CallRemove, X51CallRename, X51CallLink, X51CallMakeSymbolicLink, X51CallReadSymbolicLink,
    X51CallSetWorkingDirectory, X51CallWorkingDirectory, X51CallResizeFile,
    X51CallSetPermissions, X51CallSetOwner, X51CallSetModifiedTime,
    X51CallGetAttribute, X51CallSetAttribute, X51CallRemoveAttribute, X51CallListAttributes,
    X51CallChangeLayer, X51CallLayerAt, X51CallVolumeInformation, X51CallSynchronize, X51CallVerifyVolume,
    X51CallGrowHeap, X51CallCreateShare, X51CallMapShare, X51CallUnmapShare,
    X51CallClock, X51CallSleep, X51CallPoll, X51CallTerminalControl, X51CallOpenTerminalPair,
    X51CallPublishPort, X51CallConnectPort, X51CallAcceptPort,
    X51CallDraw, X51CallDisplayControl, X51CallPower, X51CallSystemInformation,
    X51CallControlDriver,
    X51CallOpenConnection, X51CallControlNetwork,
    X51CallForgetMemory,            // whole pages of the heap: they are empty when they are used again
    X51CallStartThread,             // where it begins, its stack, and what it is given there as the second argument
    X51CallEndThread,               // a word that becomes 0, and whose waiters are woken
    X51CallWaitOnWord,              // of the program's memory, as long as it is this; how many milliseconds, or -1
    X51CallWakeWaiters,             // of that word, at most so many
    X51CallListProcessors,          // how many milliseconds each was busy since the start
    X51CallKeepTime,                // the calling thread has to be on time (1), or not (0)
    X51CallMapMemory,               // empty memory besides the heap, for one large thing; its address
    X51CallUnmapMemory,             // all of it
    X51CallControlUpdate,           // an X51UpdateOperation, a sector, how many, and the program's memory
    X51CallSetClock,                // to universal time in seconds since 1970 (0: it stays) and thousandths, and how far the wall clock is ahead of it
    X51CallCount
};

#define X51_LONGEST_PATH 1024
#define X51_OPEN_FILE_LIMIT 64

// Opening files.
#define X51_OPEN_READ           0x01
#define X51_OPEN_WRITE          0x02
#define X51_OPEN_APPEND         0x04
#define X51_OPEN_CREATE         0x08
#define X51_OPEN_TRUNCATE       0x10
#define X51_OPEN_EXCLUSIVE      0x20    // with create: the name must be new
#define X51_OPEN_NONBLOCKING    0x40
#define X51_OPEN_CLOSE_ON_EXECUTE 0x80

enum X51SeekOrigin { X51SeekFromStart = 0, X51SeekFromPosition = 1, X51SeekFromEnd = 2 };

enum X51FileKind {
    X51KindFile = 1, X51KindDirectory = 2, X51KindSymbolicLink = 3, X51KindDevice = 4,
    X51KindPipe = 5, X51KindTerminal = 6, X51KindPort = 7, X51KindConnection = 8
};

struct X51FileInformation {
    uint32_t node, layer;       // layer 0 is the volume as it is now
    uint32_t kind, permissions;
    uint32_t linkCount, owner, group, size, deviceNumber;
    uint32_t createdTime, modifiedTime, changedTime;
    uint32_t dataBlockCount, attributeBytes;
};

struct X51DirectoryEntry { uint32_t node, kind; char name[116]; };

struct X51LayerInformation { char name[48]; uint32_t generation, createdTime; };

struct X51VolumeInformation {
    char volumeName[64];
    uint32_t blockSize, blockCount, freeBlockCount, generation, committedTime, layerCount;
    uint32_t changeCount;       // moves whenever anything in the volume changes
};

struct X51VolumeVerification { uint32_t nodesChecked, blocksChecked, damagedBlocks, wrongLinkCounts, badDirectoryEntries; };

enum X51LayerChange { X51LayerCreate = 1, X51LayerDelete = 2 };
#define X51_LAYERS_DIRECTORY "Layers"   // in the root: every layer, read-only
// In the root: what the files in /Home held before. Those of /Home/note are the files in
// /Versions/Home/note, named after the moment they were saved. They can only be removed.
#define X51_VERSIONS_DIRECTORY "Versions"

// Processes and signals.
enum X51Identity { X51IdentityProcess, X51IdentityParent, X51IdentityUser, X51IdentityGroup, X51IdentityProcessGroup, X51IdentityProcessorCount };

enum X51Signal {
    X51SignalHangUp = 1, X51SignalInterrupt = 2, X51SignalQuit = 3, X51SignalIllegalInstruction = 4,
    X51SignalTrap = 5, X51SignalAbort = 6, X51SignalArithmetic = 8, X51SignalKill = 9,
    X51SignalBadAddress = 11, X51SignalBrokenPipe = 13, X51SignalAlarm = 14, X51SignalTerminate = 15,
    X51SignalChildChanged = 20, X51SignalWindowChanged = 28,
    X51SignalLimit = 32
};
#define X51_SIGNAL_DEFAULT 0u
#define X51_SIGNAL_IGNORE  1u

#define X51_WAIT_WITHOUT_BLOCKING 1
// A wait status is the exit status in bits 8-15, or the signal that ended the process in 0-6.

enum X51ProcessState { X51ProcessReady = 1, X51ProcessSleeping = 2, X51ProcessFinished = 3 };
struct X51ProcessInformation {
    int32_t process, parent, group;
    uint32_t user, state, processorMilliseconds;
    uint32_t memoryPages;       // its own
    uint32_t sharePages;        // in shares it made, which others may use too
    uint32_t videoPages;        // likewise, for pictures
    char name[32];
};

struct X51Clock {
    uint32_t wallSeconds;       // since 1970
    uint32_t uptimeSeconds, uptimeMicroseconds;
};

struct X51SystemInformation {
    char systemName[16], release[16], machine[32], hostName[32];
    uint64_t memoryBytes, freeMemoryBytes;      // may be more than 4 GB
    uint32_t processorMegahertz, processCount;  // 0 MHz: not known
    uint32_t videoBytes, freeVideoBytes;        // 0: pictures are in the same memory as all else
    uint32_t startHoldMilliseconds;     // how long what was said while starting should stay to be read; 0: nobody looks
    uint32_t serialNumber[2];           // of this one computer; zeros: it has none
};

enum X51PowerAction { X51PowerOff = 1, X51PowerRestart = 2, X51PowerAllProcessors = 3 };     // the last starts those that do not run yet

// A new kernel and system for a computer nobody is near (./update.sh). What the firmware starts from has sectors of 512
// bytes. The next start can be a trial: of another kernel, with /System.next and /Apps.next in place of /System and /Apps.
// If nobody keeps it in time, the computer starts again as before. Only for user 0.
enum X51UpdateOperation { X51UpdateGetState = 1, X51UpdateRead, X51UpdateWrite, X51UpdateTry, X51UpdateKeep };
#define X51_UPDATE_SECTORS 128          // at once
struct X51UpdateState { uint32_t sectorCount, isTrial, secondsLeft; };

// Waiting on descriptors.
#define X51_POLL_READ   1
#define X51_POLL_WRITE  2
#define X51_POLL_HANGUP 4
struct X51PollEntry { int32_t descriptor; uint32_t wanted, ready; };

// The network. An Internet address is a number, 10.0.51.2 is 0x0A003302. A connection is a
// descriptor that is read and written: a stream like a pipe, the others in whole messages.
enum X51ConnectionKind {
    X51ConnectionDatagrams = 1,     // UDP, with one port of one computer
    X51ConnectionEcho = 2,          // what is written comes back from the other computer, if it answers pings
    X51ConnectionWaiting = 4,       // a stream another computer of this network opens to the port: opening it waits for that. For user 0
    X51ConnectionStream = 3         // TCP. Opening it waits until the other side has answered; one that is opened
                                    // nonblocking can be written once it has, or then reads as the error
};
#define X51_LONGEST_DATAGRAM 1472
enum X51NetworkState { X51NetworkSearching = 1, X51NetworkReady = 2 };
struct X51NetworkInformation {
    uint32_t isPresent, state;
    uint32_t address, mask, router, nameServer, server;     // 0: none; server: the one that gave the address
    uint32_t leaseSeconds;          // how long the address is still good; 0: for ever
    uint32_t framesReceived, framesSent;
    uint8_t hardwareAddress[6], isUnplugged, isRadio;
    int32_t clockOffset;            // how many seconds the wall clock is ahead of universal time
};
enum X51NetworkOperation {
    X51NetworkGetInformation = 1,   // X51NetworkInformation
    X51NetworkWait = 2,             // until there is an address, so many milliseconds at most
    X51NetworkRenew = 3,            // gives the address up and asks for one anew
    X51NetworkGetRadio = 4,         // X51Radio: the Wi-Fi, if this computer has one
    X51NetworkScanRadio = 5,        // looks for networks and waits for them; then they are in X51Radio
    X51NetworkJoinRadio = 6,        // X51RadioNetwork: this one from now on; X51Radio tells what becomes of it
    X51NetworkLeaveRadio = 7,
    X51BluetoothGet = 8,            // X51Bluetooth: if this computer has it
    X51BluetoothScan = 9,           // looks for keyboards and mice that can be paired and waits; then they are in X51Bluetooth
    X51BluetoothPair = 10,          // the address, 6 bytes: with this one. X51Bluetooth tells what becomes of it
    X51BluetoothForget = 11,        // the address
    X51BluetoothGetKeys = 12,       // X51BluetoothKeys: of those that are paired, to be kept for the next start
    X51BluetoothSetKeys = 13        // the same: they can connect from now on
};
#define X51_LONGEST_RADIO_NAME      32
#define X51_LONGEST_RADIO_PASSWORD  64
#define X51_RADIO_FOUND_LIMIT       40
enum X51RadioState { X51RadioOff = 0, X51RadioStarting = 1, X51RadioIdle = 2, X51RadioJoining = 3, X51RadioJoined = 4, X51RadioFailed = 5 };
struct X51RadioNetwork { char name[X51_LONGEST_RADIO_NAME + 4], password[X51_LONGEST_RADIO_PASSWORD + 4]; };     // no password: an open one
struct X51RadioFound { char name[X51_LONGEST_RADIO_NAME + 4]; int32_t signal; uint32_t channel, isSecret; };     // signal: in dBm
struct X51Radio {
    uint32_t state, error;          // error: why it does not work, or why joining failed the last time
    char name[X51_LONGEST_RADIO_NAME + 4];
    uint32_t foundCount;
    uint32_t isRemembered;          // the computer underneath keeps networks and passwords, and goes back to them itself
    struct X51RadioFound found[X51_RADIO_FOUND_LIMIT];
    // How it is joined. channel 0: not known. gigahertz: the band, 2 (2.4) or 5; width: of the channel, in MHz
    uint32_t channel, gigahertz, width, megabits;
    int32_t signal;
};

#define X51_BLUETOOTH_LIMIT         16
#define X51_BLUETOOTH_KEY_LIMIT     8
enum X51BluetoothKind { X51BluetoothKeyboard = 1, X51BluetoothMouse = 2 };
struct X51BluetoothDevice { uint8_t address[6], kind, isPaired; uint32_t isConnected; char name[40]; };
struct X51Bluetooth {
    uint32_t state, error;          // state: X51RadioOff, Starting, Idle or Failed; error: why, or why pairing failed the last time
    uint32_t isPairing;
    uint32_t code, codeDigits;      // codeDigits not 0: to be typed on the keyboard that is being paired, and then Return
    uint32_t deviceCount;
    struct X51BluetoothDevice devices[X51_BLUETOOTH_LIMIT];
};
struct X51BluetoothKeys {
    uint32_t count;
    struct { uint8_t address[6], kind, unused, key[16]; char name[40]; } keys[X51_BLUETOOTH_KEY_LIMIT];
};

// Terminals.
#define X51_TERMINAL_LINES      1   // gather whole lines, with erasing
#define X51_TERMINAL_ECHO       2
#define X51_TERMINAL_SIGNALS    4   // control-C and control-\ send signals
struct X51TerminalSettings { uint32_t flags, columns, rows; int32_t foregroundGroup; };
enum X51TerminalOperation {
    X51TerminalGetSettings = 1, X51TerminalSetSettings = 2, // all but the size
    X51TerminalTakeControl = 3,     // make it the caller's own
    X51TerminalSetSize = 4          // columns and rows only: whoever shows it and whoever uses it may change their part at the same time
};

// Where a share is.
enum X51ShareKind { X51ShareMain = 0, X51ShareVideo = 1 };   // pictures belong in video memory

// The display. Shares are memory several programs can map; surfaces to draw on are shares.
enum X51DisplayOperation {
    X51DisplayGetInformation = 1,   // X51DisplayInformation
    X51DisplayClaim = 2,            // the caller becomes the one program that runs the display
    X51DisplayShow = 3,             // X51DisplaySurface: what to scan out from the next frame
    X51DisplayWaitForFrame = 4,     // returns the frame count. With X51_DISPLAY_SINCE | an earlier count: at once if there was a frame since then
    X51DisplaySetPointerImage = 5,  // X51PointerImage
    X51DisplayMovePointer = 6,      // x << 16 | y
    X51DisplayGetSizes = 7,         // X51DisplaySizes: those the display can have
    X51DisplayIsStretched = 8,      // 1: the glass has other rows and columns than the picture shown, and nothing but the kernel can write there
    X51DisplayFlip = 9,             // X51DisplaySurface: of the same size as the one shown, in place of it from the next frame on; nothing is copied
    X51DisplayAwaitFlip = 10,       // until the monitor no longer shows the one before, which can be drawn in then. 1: the display can flip, 0: it cannot
    X51DisplayFlipLayers = 11,      // X51DisplayLayers: like X51DisplayFlip, or with the one that is shown again, and parts of another share above it
    X51DisplayShowWide = 12,        // X51DisplayWide: like X51DisplayShow, but each of two monitors shows its own part. After X51DisplayShow both show the same
    X51DisplayHasSecond = 13,       // 1: there is a second monitor, and both can show parts of one picture
    X51DisplaySecondState = 14,     // X51SecondDisplay: of a monitor that takes a while to come on. An error: this computer has none like that
    X51DisplayGetBrightness = 15,   // of a Thunderbolt display, 0 to 100. An error: there is none that can be told
    X51DisplaySetBrightness = 16    // 0 to 100, also of one that comes later
};
enum X51SecondDisplay { X51SecondIsNone = 0, X51SecondComes = 1, X51SecondShows = 2 };     // comes: it is on its way, or may be
// Sizes are in pixels; `scale` is how many of them, 1 or 2, a point should have each way.
struct X51DisplayInformation { uint32_t width, height, framesPerSecond, scale; };
struct X51DisplaySurface { uint32_t share, byteOffset, bytesPerRow, width, height, scale; };   // the display takes that size
struct X51DisplayWide {             // ground: all of the picture. A monitor makes its part as large as its glass; the main one's is what programs are told of
    struct X51DisplaySurface ground;
    uint32_t mainPart;
    struct { uint32_t x, y, width, height; } parts[2];
};
#define X51_DISPLAY_PARTS 6
struct X51DisplayLayers {           // the parts are pixels of one picture, solid, and shown where x and y say; nobody may draw there while they are
    struct X51DisplaySurface ground;
    uint32_t share, bytesPerRow, count;
    struct { uint32_t byteOffset, x, y, width, height; } parts[X51_DISPLAY_PARTS];
};
#define X51_DISPLAY_SIZE_LIMIT 24   // the same width and height may be there with each scale
#define X51_DISPLAY_SINCE 0x80000000u
struct X51DisplaySizes { uint32_t count; struct { uint32_t width, height, scale; } sizes[X51_DISPLAY_SIZE_LIMIT]; };
struct X51PointerImage { uint32_t size, hotSpotX, hotSpotY; uint32_t pixels[64 * 64]; };   // size 32 or 64: that squared pixels

enum X51DrawOperation {
    X51DrawFill = 1, X51DrawCopy = 2, X51DrawBlend = 3, X51DrawScaleBlend = 4,
    X51DrawGradient = 5, X51DrawTintCoverage = 6, X51DrawShadow = 7
};
// One drawing command. The kernel turns shares into addresses and hands these to Prism;
// the layout is the engine's own. Colours are 0xAARRGGBB, premultiplied.
// A gradient with a sourceWidth is solid and has a white light on it, `opacity` strong at
// (sourceX, sourceY) of the rectangle and gone sourceWidth away; its colours show no bands.
struct X51DrawCommand {
    uint32_t operation;
    uint32_t destinationShare, destinationBytesPerRow;
    int16_t destinationX, destinationY, destinationWidth, destinationHeight;
    uint32_t sourceShare, sourceBytesPerRow;
    int16_t sourceX, sourceY, sourceWidth, sourceHeight;
    uint32_t firstColor, secondColor, opacity, cornerRadius;
    int16_t clipX, clipY, clipWidth, clipHeight;
    uint32_t destinationByteOffset, sourceByteOffset;
    uint32_t unused[3];
};
// A list is drawn at once: nobody sees it half done.
#define X51_LONGEST_DRAW_LIST 3276

// Input events, as /dev/input gives them.
enum X51InputKind {
    X51InputKeyDown = 1, X51InputKeyUp = 2, X51InputPointerMoved = 3,
    X51InputButtonDown = 4, X51InputButtonUp = 5, X51InputScrolled = 6,
    X51InputMonitorsChanged = 7 // a second one came or went: X51DisplayHasSecond says which
};
struct X51InputEvent {
    uint32_t kind;
    uint32_t code;              // key: USB HID usage; button: its number, and the modifiers held << 8; scroll: points, a signed half word, or 0 if only lines are known
    uint32_t value;             // key: modifiers; pointer and button: x << 16 | y; scroll: lines
    uint32_t milliseconds;      // since the machine started
};
// Two keys USB has no usage for among those of keyboards: a display's brightness, F1 and F2 without Fn on a Mac's.
#define X51_KEY_DARKER          0xE8
#define X51_KEY_BRIGHTER        0xE9
#define X51_MODIFIER_SHIFT      1
#define X51_MODIFIER_CONTROL    2
#define X51_MODIFIER_OPTION     4
#define X51_MODIFIER_COMMAND    8
#define X51_MODIFIER_CAPS_LOCK  16

// Device numbers of the nodes in /dev.
enum X51Device { X51DeviceNull = 1, X51DeviceZero = 2, X51DeviceConsole = 3, X51DeviceTerminal = 4, X51DeviceInput = 5, X51DeviceRandom = 6, X51DeviceWeb = 7, X51DeviceSound = 8, X51DeviceClipboard = 9, X51DeviceFacet = 10, X51DeviceMessages = 11, X51DeviceControllers = 12 };
#define X51_FIRST_DRIVER_DEVICE 1000    // from here on those of loaded drivers, other ones at every start

// Drivers that are loaded into the kernel (Driver.h, the command driver).
enum X51DriverOperation {
    X51DriverLoad = 1,      // the path of a .driver file
    X51DriverRemove = 2,    // its name, which is the file's
    X51DriverAt = 3         // a number from 0, struct X51DriverInformation; 1, or 0 past the last
};
#define X51_LONGEST_DRIVER_NAME 31
struct X51DriverInformation { char name[X51_LONGEST_DRIVER_NAME + 1]; uint32_t memoryBytes, deviceCount, taskCount, openCount; };
#define X51_OWNER 100       // the user whose computer it is, who may load drivers as user 0 may

// /dev/clipboard is the text on the clipboard of the computer underneath, in UTF-8. Reading from its
// start takes what is there then; what was written takes its place when the file is closed.
#define X51_LONGEST_CLIPBOARD (4 * 1024 * 1024)     // bytes

// Each write to /dev/sound is one sound, played in place of the one before: 16-bit samples, one
// channel, 22050 a second. The writer does not wait for it to end. If it was opened with X51_OPEN_APPEND, each
// write goes on where the one before ends, beside such sounds; what would be heard far too late is left out.
#define X51_LONGEST_SOUND 65536     // bytes

// Every opening of /dev/web is a web page of its own, drawn by the computer underneath. It is
// read and written in whole messages.
enum X51WebMessageKind {
    // To the page.
    X51WebSetSize = 1,      // width, height in points, as all places are but a picture's; value: its scale. The first message
    X51WebGo,               // text: an address, or words to search for
    X51WebGoBack, X51WebGoForward, X51WebReload, X51WebStop,
    X51WebPointerMoved,     // x, y; value: 1 while the button is held
    X51WebButtonDown, X51WebButtonUp,   // x, y; value: the number of clicks
    X51WebScroll,           // value: lines; x: the same in points, if that is known
    X51WebKey,              // value: USB HID usage; x: modifiers; text: what it types
    X51WebEdit,             // value: X51WebEditAction
    X51WebInsertText,       // text, as if typed
    X51WebTakePicture,      // width, height, share, byteOffset, bytesPerRow: copies what has changed there at
                            // once, or everything if value is 1; answered with X51WebPictureTaken
    X51WebAnswer,           // value: 1 for yes
    X51WebPlace,            // where on the display the page is, so that the computer underneath can show it there itself.
                            // All in the display's pixels. x, y; width: 1 when it is in sight; height: 1 when something
                            // is in front of it; value: how round its lower corners are; text: the parts to leave
                            // to X51's own picture, each a struct X51WebCover
    X51WebKeyUp,            // value: USB HID usage of a key let go; 0: all of them, as they go to another window now
    // From the page.
    X51WebTitle = 100, X51WebAddress,   // text
    X51WebProgress,         // value: percent
    X51WebHistory,          // value: 1 can go back, 2 can go forward
    X51WebPictureReady,     // there is something to take
    X51WebPictureTaken,     // x, y, width, height: what was copied, maybe nothing; share: as in X51WebTakePicture; value: 1 if a GPU has drawn all of it
    X51WebDownload,         // text: a file's name; its contents follow
    X51WebDownloadData,     // value: how many bytes are still to come after these
    X51WebCopiedText,       // likewise
    X51WebQuestion          // text; value: 1 if it wants an X51WebAnswer
};
struct X51WebCover { int16_t x, y, width, height; };     // in the page
enum X51WebEditAction { X51WebCopy = 1, X51WebCut, X51WebSelectAll, X51WebUndo };
struct X51WebMessage {
    uint32_t kind, value;
    int32_t x, y, width, height;
    uint32_t textLength;
    uint32_t share, byteOffset, bytesPerRow, unused;
    char text[4096 - 44];
};
_Static_assert(sizeof(struct X51WebMessage) == 4096, "the board knows this layout");

#endif
