// The calls into the kernel, under their Unix names and X51's own.
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>
#include "KernelCall.h"
#include "Threads.h"
#include "X51.h"

char **environ;
_Static_assert(X51CallReturnFromSignal == 8, "Start.S has this number");

intptr_t x51Call(int number, uintptr_t a, uintptr_t b, uintptr_t c, uintptr_t d) { return callKernel(number, a, b, c, d); }

// The result is a small number or an error; calls that give an address use x51Call itself.
#define CALL1(number, a) (int)x51Call(number, (uintptr_t)(a), 0, 0, 0)
#define CALL2(number, a, b) (int)x51Call(number, (uintptr_t)(a), (uintptr_t)(b), 0, 0)
#define CALL3(number, a, b, c) (int)x51Call(number, (uintptr_t)(a), (uintptr_t)(b), (uintptr_t)(c), 0)
#define CALL4(number, a, b, c, d) (int)x51Call(number, (uintptr_t)(a), (uintptr_t)(b), (uintptr_t)(c), (uintptr_t)(d))

// The Unix way: -1, and the reason in errno.
static int unixResult(int result) {
    if (result >= 0) return result;
    errno = -result;
    return -1;
}

int open(const char *path, int flags, ...) {
    va_list arguments;
    va_start(arguments, flags);
    int permissions = flags & O_CREAT ? va_arg(arguments, int) : 0;
    va_end(arguments);
    return unixResult(CALL3(X51CallOpen, path, flags, permissions));
}
ssize_t read(int descriptor, void *memory, size_t byteCount) { return unixResult(CALL3(X51CallRead, descriptor, memory, byteCount)); }
ssize_t write(int descriptor, const void *memory, size_t byteCount) { return unixResult(CALL3(X51CallWrite, descriptor, memory, byteCount)); }
int close(int descriptor) { return unixResult(CALL1(X51CallClose, descriptor)); }
long lseek(int descriptor, long offset, int origin) { return unixResult(CALL3(X51CallSeek, descriptor, offset, origin)); }
int dup(int descriptor) { return unixResult(CALL2(X51CallDuplicate, descriptor, -1)); }
int dup2(int descriptor, int wanted) { return unixResult(CALL2(X51CallDuplicate, descriptor, wanted)); }
int pipe(int descriptors[2]) { return unixResult(CALL1(X51CallPipe, descriptors)); }
int ftruncate(int descriptor, long size) { return unixResult(CALL2(X51CallResizeFile, descriptor, size)); }
pid_t fork(void) {
    lockForFork();
    int result = (int)x51Call(X51CallFork, 0, 0, 0, 0);
    unlockAfterFork(result == 0);
    return unixResult(result);
}
int execve(const char *path, char *const arguments[], char *const environment[]) { return unixResult(CALL3(X51CallExecute, path, arguments, environment)); }
pid_t getpid(void) { return CALL1(X51CallProcessIdentity, X51IdentityProcess); }
pid_t getppid(void) { return CALL1(X51CallProcessIdentity, X51IdentityParent); }
int getuid(void) { return CALL1(X51CallProcessIdentity, X51IdentityUser); }
int getgid(void) { return CALL1(X51CallProcessIdentity, X51IdentityGroup); }
pid_t getpgrp(void) { return CALL1(X51CallProcessIdentity, X51IdentityProcessGroup); }
int setuid(int user) { return unixResult(CALL2(X51CallSetIdentity, user, user)); }
int setpgid(pid_t process, pid_t group) { return unixResult(CALL2(X51CallSetProcessGroup, process, group)); }
int unlink(const char *path) { return unixResult(CALL2(X51CallRemove, path, 0)); }
int rmdir(const char *path) { return unixResult(CALL2(X51CallRemove, path, 1)); }
int link(const char *existing, const char *added) { return unixResult(CALL2(X51CallLink, existing, added)); }
int symlink(const char *target, const char *path) { return unixResult(CALL2(X51CallMakeSymbolicLink, target, path)); }
ssize_t readlink(const char *path, char *target, size_t capacity) { return unixResult(CALL3(X51CallReadSymbolicLink, path, target, capacity)); }
int rename(const char *from, const char *to) { return unixResult(CALL2(X51CallRename, from, to)); }
int remove(const char *path) { return unlink(path) == 0 || (errno == EISDIR && rmdir(path) == 0) ? 0 : -1; }
int mkdir(const char *path, int permissions) { return unixResult(CALL2(X51CallMakeDirectory, path, permissions)); }
int chmod(const char *path, int permissions) { return unixResult(CALL2(X51CallSetPermissions, path, permissions)); }
int chown(const char *path, int owner, int group) { return unixResult(CALL3(X51CallSetOwner, path, owner, group)); }
int chdir(const char *path) { return unixResult(CALL1(X51CallSetWorkingDirectory, path)); }
char *getcwd(char *path, size_t capacity) { return unixResult(CALL2(X51CallWorkingDirectory, path, capacity)) < 0 ? NULL : path; }
int waitpid(int process, int *status, int options) { return unixResult(CALL3(X51CallWait, process, status, options)); }
int wait(int *status) { return waitpid(-1, status, 0); }
int kill(int process, int number) { return unixResult(CALL2(X51CallSendSignal, process, number)); }
extern void signalTrampoline(void);
int signal(int number, sighandler_t handler) { return unixResult(CALL3(X51CallSetSignalAction, number, handler, signalTrampoline)); }
void _exit(int status) { CALL1(X51CallExit, status); for (;;) {} }
unsigned sleep(unsigned seconds) { x51Sleep(seconds * 1000); return 0; }
int usleep(unsigned microseconds) { return unixResult(x51Sleep((microseconds + 999) / 1000)); }
void sync(void) { x51Call(X51CallSynchronize, 0, 0, 0, 0); }
void *sbrk(intptr_t difference) { intptr_t result = x51Call(X51CallGrowHeap, (uintptr_t)difference, 0, 0, 0); return result < 0 ? (void *)-1 : (void *)result; }

int isatty(int descriptor) {
    struct X51TerminalSettings settings;
    return x51GetTerminalSettings(descriptor, &settings) == 0;
}

int execvp(const char *name, char *const arguments[]) {
    if (strchr(name, '/')) return execve(name, arguments, environ);
    const char *path = getenv("PATH");
    if (!path) path = "/System/Programs";
    int lastError = ENOENT;
    while (*path) {
        size_t length = strcspn(path, ":");
        char candidate[X51_LONGEST_PATH];
        if (length + strlen(name) + 2 <= sizeof candidate) {
            snprintf(candidate, sizeof candidate, "%.*s/%s", (int)length, path, name);
            execve(candidate, arguments, environ);
            if (errno != ENOENT && errno != ENOTDIR) lastError = errno;
        }
        path += length;
        if (*path == ':') path++;
    }
    errno = lastError;
    return -1;
}

struct X51OpenDirectory { int descriptor, count, position; struct X51DirectoryEntry entries[32]; struct dirent current; };

DIR *opendir(const char *path) {
    int descriptor = open(path, O_RDONLY | O_CLOEXEC);
    if (descriptor < 0) return NULL;
    struct X51FileInformation information;
    if (x51DescriptorInformation(descriptor, &information) == 0 && information.kind != X51KindDirectory) { close(descriptor); errno = ENOTDIR; return NULL; }
    DIR *directory = calloc(1, sizeof *directory);
    if (!directory) { close(descriptor); return NULL; }
    directory->descriptor = descriptor;
    return directory;
}

struct dirent *readdir(DIR *directory) {
    if (directory->position == directory->count) {
        directory->position = 0;
        directory->count = CALL3(X51CallReadDirectory, directory->descriptor, directory->entries, 32);
        if (directory->count <= 0) { directory->count = 0; return NULL; }
    }
    struct X51DirectoryEntry *entry = &directory->entries[directory->position++];
    directory->current.d_ino = entry->node;
    directory->current.d_type = entry->kind;
    memcpy(directory->current.d_name, entry->name, sizeof entry->name);
    return &directory->current;
}

int closedir(DIR *directory) { int status = close(directory->descriptor); free(directory); return status; }

int x51FileInformation(const char *path, struct X51FileInformation *information, int followsLinks) { return CALL3(X51CallFileInformation, path, information, followsLinks); }
int x51DescriptorInformation(int descriptor, struct X51FileInformation *information) { return CALL2(X51CallDescriptorInformation, descriptor, information); }
int x51SetModifiedTime(const char *path, uint32_t seconds) { return CALL2(X51CallSetModifiedTime, path, seconds); }
int x51GetAttribute(const char *path, const char *name, void *value, size_t capacity) { return CALL4(X51CallGetAttribute, path, name, value, capacity); }
int x51SetAttribute(const char *path, const char *name, const void *value, size_t byteCount) { return CALL4(X51CallSetAttribute, path, name, value, byteCount); }
int x51RemoveAttribute(const char *path, const char *name) { return CALL2(X51CallRemoveAttribute, path, name); }
int x51ListAttributes(const char *path, char *names, size_t capacity) { return CALL3(X51CallListAttributes, path, names, capacity); }
int x51CreateLayer(const char *name) { return CALL2(X51CallChangeLayer, X51LayerCreate, name); }
int x51DeleteLayer(const char *name) { return CALL2(X51CallChangeLayer, X51LayerDelete, name); }
int x51LayerAt(uint32_t index, struct X51LayerInformation *information) { return CALL2(X51CallLayerAt, index, information); }
int x51VolumeInformation(struct X51VolumeInformation *information) { return CALL1(X51CallVolumeInformation, information); }
int x51VerifyVolume(struct X51VolumeVerification *verification) { return CALL1(X51CallVerifyVolume, verification); }
int x51ListProcesses(struct X51ProcessInformation *processes, uint32_t capacity) { return CALL2(X51CallListProcesses, processes, capacity); }
int x51SystemInformation(struct X51SystemInformation *information) { return CALL1(X51CallSystemInformation, information); }
void x51ReadClock(struct X51Clock *clock) { CALL1(X51CallClock, clock); }
int x51ForgetMemory(void *memory, size_t byteCount) { return CALL2(X51CallForgetMemory, memory, byteCount); }
void *x51MapMemory(size_t byteCount) { intptr_t result = x51Call(X51CallMapMemory, byteCount, 0, 0, 0); return result < 0 ? NULL : (void *)result; }
int x51UnmapMemory(void *memory) { return CALL1(X51CallUnmapMemory, memory); }
int x51SetClock(uint32_t universalSeconds, uint32_t milliseconds, int32_t offset) { return CALL3(X51CallSetClock, universalSeconds, milliseconds, offset); }
int x51ReadUptime(struct X51Clock *clock) { return CALL2(X51CallClock, clock, 1); }
uint32_t x51Milliseconds(void) { struct X51Clock clock; x51ReadUptime(&clock); return clock.uptimeSeconds * 1000 + clock.uptimeMicroseconds / 1000; }
int x51Sleep(uint32_t milliseconds) { return CALL1(X51CallSleep, milliseconds); }
int x51Poll(struct X51PollEntry *entries, uint32_t count, int timeoutMilliseconds) { return CALL3(X51CallPoll, entries, count, timeoutMilliseconds); }
int x51GetTerminalSettings(int descriptor, struct X51TerminalSettings *settings) { return CALL3(X51CallTerminalControl, descriptor, X51TerminalGetSettings, settings); }
int x51SetTerminalSettings(int descriptor, const struct X51TerminalSettings *settings) { return CALL3(X51CallTerminalControl, descriptor, X51TerminalSetSettings, settings); }
int x51SetTerminalSize(int descriptor, uint32_t columns, uint32_t rows) {
    struct X51TerminalSettings settings = { .columns = columns, .rows = rows };
    return CALL3(X51CallTerminalControl, descriptor, X51TerminalSetSize, &settings);
}
int x51TakeTerminal(int descriptor) { return CALL3(X51CallTerminalControl, descriptor, X51TerminalTakeControl, 0); }
int x51OpenTerminalPair(int descriptors[2]) { return CALL1(X51CallOpenTerminalPair, descriptors); }
void *x51CreateShare(uint32_t byteCount, enum X51ShareKind kind, uint32_t *share) { intptr_t result = x51Call(X51CallCreateShare, byteCount, kind, (uintptr_t)share, 0); return result < 0 ? NULL : (void *)result; }
void *x51MapShare(uint32_t share) { intptr_t result = x51Call(X51CallMapShare, share, 0, 0, 0); return result < 0 ? NULL : (void *)result; }
int x51UnmapShare(void *memory) { return CALL1(X51CallUnmapShare, memory); }
int x51PublishPort(const char *name) { return CALL1(X51CallPublishPort, name); }
int x51ConnectPort(const char *name) { return CALL1(X51CallConnectPort, name); }
int x51AcceptPort(int descriptor, int flags) { return CALL2(X51CallAcceptPort, descriptor, flags); }
int x51Draw(const struct X51DrawCommand *commands, uint32_t count) { return CALL2(X51CallDraw, commands, count); }
int x51ControlDisplay(enum X51DisplayOperation operation, uintptr_t argument) { return CALL2(X51CallDisplayControl, operation, argument); }
int x51OpenConnection(enum X51ConnectionKind kind, uint32_t address, uint32_t port, int flags) { return CALL4(X51CallOpenConnection, kind, address, port, flags); }
int x51ControlNetwork(enum X51NetworkOperation operation, uintptr_t argument) { return CALL2(X51CallControlNetwork, operation, argument); }
int x51Random(void *memory, size_t byteCount) {
    int device = CALL3(X51CallOpen, "/dev/random", O_RDONLY | O_CLOEXEC, 0);
    if (device < 0) return device;
    int count = CALL3(X51CallRead, device, memory, byteCount);
    close(device);
    return count < 0 ? count : count == (int)byteCount ? 0 : -X51ErrorDevice;
}
int x51ProcessorCount(void) { return CALL1(X51CallProcessIdentity, X51IdentityProcessorCount); }
int x51KeepTime(int keepsTime) { return CALL1(X51CallKeepTime, keepsTime); }
int x51ListProcessors(uint32_t *busyMilliseconds, uint32_t capacity) { return CALL2(X51CallListProcessors, busyMilliseconds, capacity); }
long sysconf(int what) { if (what == _SC_NPROCESSORS_ONLN) return x51ProcessorCount(); errno = EINVAL; return -1; }
int x51ControlUpdate(enum X51UpdateOperation operation, uint32_t sector, uint32_t count, void *memory) { return CALL4(X51CallControlUpdate, operation, sector, count, memory); }
int x51SwitchPower(enum X51PowerAction action) { return CALL1(X51CallPower, action); }
int x51LoadDriver(const char *path) { return CALL2(X51CallControlDriver, X51DriverLoad, path); }
int x51RemoveDriver(const char *name) { return CALL2(X51CallControlDriver, X51DriverRemove, name); }
int x51DriverAt(uint32_t index, struct X51DriverInformation *information) { return CALL3(X51CallControlDriver, X51DriverAt, index, information); }

time_t time(time_t *result) {
    struct X51Clock clock;
    x51ReadClock(&clock);
    if (result) *result = (time_t)clock.wallSeconds;
    return (time_t)clock.wallSeconds;
}
int gettimeofday(struct timeval *moment, void *unused) { // the parts of a second are those since the start, which only go forward
    struct X51Clock clock;
    x51ReadClock(&clock);
    moment->tv_sec = (long)clock.wallSeconds;
    moment->tv_usec = (long)clock.uptimeMicroseconds;
    return 0;
}
