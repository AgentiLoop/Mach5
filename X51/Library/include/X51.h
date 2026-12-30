// X51's own calls, beyond the Unix ones: attributes, layers, shares, ports, the display.
// Each returns a negated X51Error when it fails.
#ifndef X51_NATIVE_H
#define X51_NATIVE_H
#include <stddef.h>
#include "X51System.h"

intptr_t x51Call(int number, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d);

int x51FileInformation(const char *path, struct X51FileInformation *information, int followsLinks);
int x51DescriptorInformation(int descriptor, struct X51FileInformation *information);
int x51SetModifiedTime(const char *path, uint32_t seconds);
int x51GetAttribute(const char *path, const char *name, void *value, size_t capacity);  // the value's length
int x51SetAttribute(const char *path, const char *name, const void *value, size_t byteCount);
int x51RemoveAttribute(const char *path, const char *name);
int x51ListAttributes(const char *path, char *names, size_t capacity);
int x51CreateLayer(const char *name);
int x51DeleteLayer(const char *name);
int x51LayerAt(uint32_t index, struct X51LayerInformation *information);                // 1, or 0 past the last
// The older versions of a file, which may be gone itself, the oldest first; how many (Versions.c).
#define X51_MOST_VERSIONS 42        // 32 that were kept when it changed, and one from each layer
struct X51FileVersion { char path[X51_LONGEST_PATH], layer[48]; uint32_t modifiedTime, size; };  // layer: empty, or the one it is from
int x51ListVersions(const char *path, struct X51FileVersion *versions, int capacity);
int x51VolumeInformation(struct X51VolumeInformation *information);
int x51VerifyVolume(struct X51VolumeVerification *verification);
int x51ListProcesses(struct X51ProcessInformation *processes, uint32_t capacity);
// Game controllers as they are now; how many places there are, of which those with a kind have one, or an error. It never waits.
int x51ReadControllers(struct X51Controller *controllers, int capacity);
// Its motors run, the heavy and the light one from 0 to 65535, for at most 10 seconds; 0 for both stops them. number: X51Controller's, or 0 for all. They stop when the program ends. 0 or an error.
int x51RumbleController(uint32_t number, uint32_t low, uint32_t high, uint32_t milliseconds);
// The four buttons from X51ButtonUp on, of one with a stick, too: where its first stick leans, that far from the middle.
uint32_t x51ControllerDirections(const struct X51Controller *controller);
int x51SystemInformation(struct X51SystemInformation *information);
void x51ReadClock(struct X51Clock *clock);
int x51ReadUptime(struct X51Clock *clock);       // much faster, but wallSeconds is 0
// Universal time (0 seconds: only the offset changes) and how many seconds the wall clock is ahead of it. Not where the clock is the Mac's.
int x51SetClock(uint32_t universalSeconds, uint32_t milliseconds, int32_t offset);
// Time zones (TimeZone.c). The program timekeeper keeps the clock to the one that was chosen.
#define X51_LONGEST_TIME_ZONE 64
#define X51_TIME_ZONE_FILE "/Home/.desktop/TimeZone"
#define X51_TIME_SERVER_FILE "/Temporary/TimeServer"   // which one has set the clock, and when in universal time; none: it was not set yet
void x51ReadTimeZone(char *name, size_t capacity);     // UTC if there is none
int x51TimeZoneRule(const char *name, char *rule, size_t capacity);    // the one in /System/TimeZones. 0 or an error
int x51ZoneOffset(const char *rule, uint32_t universalSeconds);        // how many seconds clocks there are ahead at that time
int x51ForgetMemory(void *memory, size_t byteCount);   // of the heap, as malloc gives it: what is in its whole pages is lost, and the machine has them back until they are used again
void *x51MapMemory(size_t byteCount);   // empty, besides the heap; NULL: there is no room. A program can have some dozens
int x51UnmapMemory(void *memory);
void x51ForgetFreeMemory(void);                  // the same for all that has been given to free
uint32_t x51Milliseconds(void);                 // since the machine started
int x51Sleep(uint32_t milliseconds);
int x51Poll(struct X51PollEntry *entries, uint32_t count, int timeoutMilliseconds);
int x51GetTerminalSettings(int descriptor, struct X51TerminalSettings *settings);
int x51SetTerminalSettings(int descriptor, const struct X51TerminalSettings *settings);   // not the size
int x51SetTerminalSize(int descriptor, uint32_t columns, uint32_t rows);
int x51TakeTerminal(int descriptor);
int x51OpenTerminalPair(int descriptors[2]);    // the controller, then the programs' side
void *x51CreateShare(uint32_t byteCount, enum X51ShareKind kind, uint32_t *share);
void *x51MapShare(uint32_t share);
int x51UnmapShare(void *memory);
int x51PublishPort(const char *name);
int x51ConnectPort(const char *name);
int x51AcceptPort(int descriptor, int flags);     // flags: X51_OPEN_NONBLOCKING or 0
int x51Draw(const struct X51DrawCommand *commands, uint32_t count);
int x51ControlDisplay(enum X51DisplayOperation operation, uintptr_t argument);
int x51ProcessorCount(void);                    // how many run programs
// The calling thread is one for sounds or pictures that has to be on time, or is not any more. It goes before all others
// when it wakes up, whatever they compute; but all such threads together have no more than three quarters of the processors' time that way.
int x51KeepTime(int keepsTime);
int x51ListProcessors(uint32_t *busyMilliseconds, uint32_t capacity);  // how long each of them was busy since the start; how many they are
int x51ControlUpdate(enum X51UpdateOperation operation, uint32_t sector, uint32_t count, void *memory);
int x51SwitchPower(enum X51PowerAction action);
int x51LoadDriver(const char *path);
int x51RemoveDriver(const char *name);
int x51DriverAt(uint32_t index, struct X51DriverInformation *information);  // 1, or 0 past the last
int x51OpenConnection(enum X51ConnectionKind kind, uint32_t address, uint32_t port, int flags);   // flags: X51_OPEN_NONBLOCKING or 0
// If a program sets it, it is called about 25 times a second while a connection keeps the program
// waiting, so that it can go on with other things; if it answers anything but 0 the waiting ends.
extern int (*x51WhileWaiting)(void);
int x51ControlNetwork(enum X51NetworkOperation operation, uintptr_t argument);

int x51Random(void *memory, size_t byteCount);      // bytes nobody can guess, from /dev/random: 0 or an error

// Internet addresses and names (Network.c).
#define X51_ADDRESS_TEXT 16
char *x51AddressText(uint32_t address, char text[X51_ADDRESS_TEXT]);
int x51ReadAddress(const char *text, uint32_t *address);            // whether it is one, like 10.0.51.1
// The addresses of a computer, up to `capacity`; how many. A name server is asked if it is a name.
int x51LookUpName(const char *name, uint32_t *addresses, int capacity);
#endif
