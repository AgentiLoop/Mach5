// Drivers that are loaded into the running kernel: files made by cc -driver, on the Mac or here.
// What they can use is in Shared/Driver.h.
#include "Kernel.h"

#ifdef __aarch64__
#include "DriverKernel.h"

typedef struct Driver {
    char name[X51_LONGEST_DRIVER_NAME + 1];
    uint8_t *image;
    uint32_t pageCount;
    int (*stop)(void);
    uint32_t deviceCount, taskCount, openCount;
    int isChanging;                     // starts or ends: leave it alone
    struct Driver *next;
} Driver;

struct DriverDevice {
    uint32_t number;
    char name[X51_LONGEST_DRIVER_NAME + 1];
    const DeviceCalls *calls;
    void *context;
    Driver *driver;
    struct DriverDevice *next;
};

typedef struct DriverTask { Process *process; Driver *driver; void (*body)(void *context); void *context; struct DriverTask *next; } DriverTask;
typedef struct DriverInterrupt { uint32_t number; Driver *driver; struct DriverInterrupt *next; } DriverInterrupt;

static Driver *allDrivers;
static DriverDevice *allDevices;
static DriverTask *allTasks;
static DriverInterrupt *allInterrupts;
static uint32_t nextDeviceNumber = X51_FIRST_DRIVER_DEVICE;

#define PATIENCE_MILLISECONDS 3000u     // with tasks that should end

static Driver *driverAt(uintptr_t address) {
    Driver *driver = allDrivers;
    while (driver && address - (uintptr_t)driver->image >= (uintptr_t)driver->pageCount * PAGE_SIZE) driver = driver->next;
    return driver;
}

void nameDriver(uintptr_t address) {
    const Driver *driver = driverAt(address);
    if (driver) kernelPrint("\nThe driver %s did this, %x bytes from its start.", driver->name, (unsigned)(address - (uintptr_t)driver->image));
}

// MARK: - What drivers call

static void *allocateForDriver(uint32_t byteCount) { return kernelAllocate(byteCount); }
static void *allocateLarge(uint32_t byteCount) { return allocateProgramPageRow((uint32_t)(ROUND_UP_TO_PAGE(byteCount > 2048 ? byteCount : PAGE_SIZE) / PAGE_SIZE)); }     // released as a row, too
static void releaseForDriver(void *memory, uint32_t byteCount) { if (memory) kernelRelease(memory, byteCount); }
static void copyMemory(void *destination, const void *source, uint32_t byteCount) { memmove(destination, source, byteCount); }
static void fillMemory(void *memory, int value, uint32_t byteCount) { memset(memory, value, byteCount); }

static uint32_t readRegister(uint64_t address) {
    uint32_t value;
    __asm__ volatile("ldr %w0, [%1]; dsb sy" : "=r"(value) : "r"(kernelAddress(address)) : "memory");
    return value;
}
static void writeRegister(uint64_t address, uint32_t value) { __asm__ volatile("dsb sy; str %w0, [%1]; dsb sy" :: "r"(value), "r"(kernelAddress(address)) : "memory"); }
static int tryRegister(uint64_t address, uint32_t *value) { return readSafely(kernelAddress(address), value); }
static void *deviceMemory(uint64_t address) { return kernelAddress(address); }
static uint64_t addressForDevice(const void *memory) { return physicalAddress(memory); }

static void settleMemory(const void *memory, uint32_t byteCount) {
    uintptr_t cacheType;
    __asm__ volatile("mrs %0, ctr_el0" : "=r"(cacheType));
    uintptr_t line = 4u << (cacheType >> 16 & 15), end = (uintptr_t)memory + byteCount;
    for (uintptr_t address = (uintptr_t)memory & ~(line - 1); address < end; address += line) __asm__ volatile("dc civac, %0" :: "r"(address) : "memory");
    __asm__ volatile("dsb sy" ::: "memory");
}

static uint64_t uptimeMicroseconds(void) {
    uint64_t ticks = readTimeBase();
    return ticks / timeBaseHertz * 1000000 + ticks % timeBaseHertz * 1000000 / timeBaseHertz;
}
static void waitMicroseconds(uint32_t microseconds) { for (uint64_t end = uptimeMicroseconds() + microseconds; uptimeMicroseconds() < end;) {} }

static void sleepForDriver(uint32_t milliseconds) {
    static const char sleepers;
    sleepOn(&sleepers, 0, readTimeBase() + ticksFromMilliseconds(milliseconds));
}
static int sleepOnForDriver(const void *channel, uint32_t milliseconds) { return sleepOn(channel, 1, milliseconds ? readTimeBase() + ticksFromMilliseconds(milliseconds) : 0); }

static int handleInterruptForDriver(uint32_t number, void (*handler)(void *context), void *context) {
    Driver *driver = driverAt((uintptr_t)handler);
    DriverInterrupt *interrupt = driver ? kernelAllocate(sizeof *interrupt) : NULL;
    if (!interrupt) return driver ? -X51ErrorOutOfMemory : -X51ErrorInvalid;
    int status = handleBoardInterrupt(number, handler, context);
    if (status < 0) { kernelRelease(interrupt, sizeof *interrupt); return status; }
    *interrupt = (DriverInterrupt){ number, driver, allInterrupts };
    allInterrupts = interrupt;
    return 0;
}

static void runTask(void) {
    DriverTask **link = &allTasks;
    while ((*link)->process != currentProcess) link = &(*link)->next;
    DriverTask *task = *link;
    task->body(task->context);
    link = &allTasks;       // it may have changed meanwhile
    while (*link != task) link = &(*link)->next;
    *link = task->next;
    task->driver->taskCount--;
    wakeSleepers(&task->driver->taskCount);
    kernelRelease(task, sizeof *task);
    endKernelProcess();
}

static int startTask(const char *name, void (*body)(void *context), void *context) {
    Driver *driver = driverAt((uintptr_t)body);
    DriverTask *task = driver ? kernelAllocate(sizeof *task) : NULL;
    if (!task) return driver ? -X51ErrorOutOfMemory : -X51ErrorInvalid;
    *task = (DriverTask){ startKernelProcess(name, runTask), driver, body, context, allTasks };
    allTasks = task;
    driver->taskCount++;
    return 0;
}

#ifdef APPLE_SILICON
static Driver ownDriver = { .name = "kernel" };       // of devices that are the kernel's own
#endif

static int publishDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context) {
    Driver *driver = driverAt((uintptr_t)calls);
#ifdef APPLE_SILICON
    if (!driver) driver = &ownDriver;
#endif
    uint32_t length = (uint32_t)strlen(name);
    if (!driver || length == 0 || length > X51_LONGEST_DRIVER_NAME) return -X51ErrorInvalid;
    for (const DriverDevice *device = allDevices; device; device = device->next) if (strcmp(device->name, name) == 0) return -X51ErrorExists;
    DriverDevice *device = kernelAllocate(sizeof *device);
    if (!device) return -X51ErrorOutOfMemory;
    *device = (DriverDevice){ .number = nextDeviceNumber++, .calls = calls, .context = context, .driver = driver, .next = allDevices };
    copyText(device->name, name, sizeof device->name);
    allDevices = device;        // now, since the next line sleeps and the name must be taken
    driver->deviceCount++;
    int status = addDeviceNode(name, device->number, permissions);
    if (status == 0) return 0;
    DriverDevice **link = &allDevices;
    while (*link != device) link = &(*link)->next;
    *link = device->next;
    driver->deviceCount--;
    kernelRelease(device, sizeof *device);
    return status;
}

#ifdef APPLE_SILICON
int publishOwnDevice(const char *name, uint32_t permissions, const DeviceCalls *calls, void *context) { return publishDevice(name, permissions, calls, context); }
#endif

static void addInput(uint32_t kind, uint32_t code, uint32_t value) { addInputEvent(kind, code, value); inputWasAdded(); }

static const DriverKernel functions = {
    X51_DRIVER_VERSION, boardName, kernelPrint, formatText, allocateForDriver, releaseForDriver, copyMemory, fillMemory,
    readRegister, writeRegister, tryRegister, deviceMemory, addressForDevice, settleMemory, askBoardFirmware, handleInterruptForDriver,
    uptimeMilliseconds, uptimeMicroseconds, waitMicroseconds, sleepForDriver, sleepOnForDriver, notifyStream, startTask, publishDevice,
    addInput, wallClockSeconds, setWallClock, allocateLarge, holdShareAt, releaseShareAt
};

// MARK: - Their devices, as files

int openDriverDevice(uint32_t number, DriverDevice **result) {
    DriverDevice *device = allDevices;
    while (device && device->number != number) device = device->next;
    if (!device || device->driver->isChanging) return -X51ErrorDevice;  // its name may have stayed when the power went
    device->driver->openCount++;        // first: opening may sleep
    int status = device->calls->open ? device->calls->open(device->context) : 0;
    if (status < 0) device->driver->openCount--; else *result = device;
    return status < 0 ? status : 0;
}
void closeDriverDevice(DriverDevice *device) {
    if (device->calls->close) device->calls->close(device->context);
    device->driver->openCount--;
}
int useDriverDevice(DriverDevice *device, UserAddress address, uint32_t byteCount, uint32_t *position, int isNonblocking, int isWrite) {
    DeviceRequest request = { (uint8_t *)address, byteCount, position, isNonblocking };
    int (*use)(void *, DeviceRequest *) = isWrite ? device->calls->write : device->calls->read;
    return use ? use(device->context, &request) : -X51ErrorNotSupported;
}
int driverDeviceReadiness(const DriverDevice *device) { return device->calls->ready ? device->calls->ready(device->context) : X51_POLL_READ | X51_POLL_WRITE; }

// MARK: - Loading and removing

// Takes back all that the driver was given. It may still say no if its tasks go on.
static int takeAway(Driver *driver) {
    uint64_t limit = readTimeBase() + ticksFromMilliseconds(PATIENCE_MILLISECONDS);
    while (driver->taskCount) if (sleepOn(&driver->taskCount, 0, limit) == 1) return -X51ErrorBusy;
    for (DriverInterrupt **link = &allInterrupts; *link;) {
        DriverInterrupt *interrupt = *link;
        if (interrupt->driver != driver) { link = &interrupt->next; continue; }
        *link = interrupt->next;
        handleBoardInterrupt(interrupt->number, NULL, NULL);
        kernelRelease(interrupt, sizeof *interrupt);
    }
    for (;;) {
        DriverDevice **link = &allDevices;
        while (*link && (*link)->driver != driver) link = &(*link)->next;
        DriverDevice *device = *link;
        if (!device) break;
        *link = device->next;
        removeDeviceNode(device->name, device->number);     // sleeps: from the start again
        kernelRelease(device, sizeof *device);
    }
    Driver **link = &allDrivers;
    while (*link != driver) link = &(*link)->next;
    *link = driver->next;
    releasePageRow(driver->image, driver->pageCount);
    kernelRelease(driver, sizeof *driver);
    return 0;
}

static Driver *findDriver(const char *name) {
    Driver *driver = allDrivers;
    while (driver && strcmp(driver->name, name) != 0) driver = driver->next;
    return driver;
}

// Puts the file's contents in place and says where they want the kernel.
static int readImage(Location location, const struct X51DriverFile *head, uint8_t *image) {
    int status = readVolumeNode(location, sizeof *head, image, head->fileBytes);
    if (status != (int)head->fileBytes) return status < 0 ? status : -X51ErrorNotExecutable;
    uint32_t fixupBytes = head->fixupCount * 4;
    uint32_t *fixups = fixupBytes ? kernelAllocate(fixupBytes) : NULL;
    if (fixupBytes && !fixups) return -X51ErrorOutOfMemory;
    if (fixupBytes) status = readVolumeNode(location, (uint32_t)sizeof *head + head->fileBytes, fixups, fixupBytes);
    status = fixupBytes && status != (int)fixupBytes ? -X51ErrorNotExecutable : 0;
    for (uint32_t index = 0; index < head->fixupCount && status == 0; index++) {
        uint64_t address;
        if (fixups[index] > head->fileBytes - sizeof address) { status = -X51ErrorNotExecutable; break; }
        memcpy(&address, image + fixups[index], sizeof address);
        address += (uintptr_t)image;
        memcpy(image + fixups[index], &address, sizeof address);
    }
    if (fixupBytes) kernelRelease(fixups, fixupBytes);
    return status;
}

static int loadDriver(const char *path) {
    static const char ending[] = ".driver";
    const char *name = path;
    for (const char *character = path; *character; character++) if (*character == '/') name = character + 1;
    uint32_t length = (uint32_t)strlen(name), endingLength = sizeof ending - 1;
    if (length > endingLength && strcmp(name + length - endingLength, ending) == 0) length -= endingLength;
    if (length == 0 || length > X51_LONGEST_DRIVER_NAME) return -X51ErrorInvalid;

    Driver *driver = kernelAllocate(sizeof *driver);
    if (!driver) return -X51ErrorOutOfMemory;
    copyText(driver->name, name, length + 1);
    Location location;
    StrataNodeInformation information;
    struct X51DriverFile head;
    int status = openVolumeNode(path, &location, &information);
    if (status < 0) { kernelRelease(driver, sizeof *driver); return status; }
    status = (information.mode & STRATA_KIND_MASK) == STRATA_KIND_FILE ? mayAccess(&information, 4) : -X51ErrorNotExecutable;
    if (status == 0) status = readVolumeNode(location, 0, &head, sizeof head) == (int)sizeof head ? 0 : -X51ErrorNotExecutable;
    if (status == 0 && (head.mark != X51_DRIVER_MARK || head.version > X51_DRIVER_VERSION || head.fileBytes < 8 || head.memoryBytes < head.fileBytes || head.memoryBytes > X51_LARGEST_DRIVER
                        || head.start >= head.fileBytes || head.stop >= head.fileBytes || head.kernelPlace > head.memoryBytes - 8 || head.fixupCount > head.fileBytes / 8)) status = -X51ErrorNotExecutable;
    if (status == 0) {
        driver->pageCount = (uint32_t)(ROUND_UP_TO_PAGE(head.memoryBytes) / PAGE_SIZE);
        driver->image = allocatePageRow(driver->pageCount);
        status = driver->image ? readImage(location, &head, driver->image) : -X51ErrorOutOfMemory;
    }
    releaseNode(location);
    if (status == 0 && findDriver(driver->name)) status = -X51ErrorExists;     // looked for now: nothing sleeps until it is on the list
    if (status < 0) {
        if (driver->image) releasePageRow(driver->image, driver->pageCount);
        kernelRelease(driver, sizeof *driver);
        return status;
    }
    const DriverKernel *kernel = &functions;
    memcpy(driver->image + head.kernelPlace, &kernel, sizeof kernel);
    makeExecutable(driver->image, head.memoryBytes);
    driver->stop = head.stop ? (int (*)(void))(uintptr_t)(driver->image + head.stop) : NULL;
    driver->isChanging = 1;
    driver->next = allDrivers;
    allDrivers = driver;
    status = ((int (*)(void))(uintptr_t)(driver->image + head.start))();
    driver->isChanging = 0;
    if (status >= 0) return 0;
    if (driver->stop && driver->taskCount) driver->stop();
    if (takeAway(driver) < 0) kernelPrint("The driver %s did not start, but its tasks go on.\n", driver->name);
    return status;
}

static int removeDriver(const char *name) {
    Driver *driver = findDriver(name);
    if (!driver) return -X51ErrorNotFound;
    if (driver->isChanging || driver->openCount) return -X51ErrorBusy;
    driver->isChanging = 1;
    int status = driver->stop ? driver->stop() : 0;
    if (status >= 0) status = takeAway(driver);
    if (status < 0) driver->isChanging = 0;
    return status;
}

static int describeDriver(uint32_t index, UserAddress address) {
    const Driver *driver = allDrivers;
    for (; driver && index; index--) driver = driver->next;
    if (!driver) return 0;
    struct X51DriverInformation information = { .memoryBytes = driver->pageCount * PAGE_SIZE, .deviceCount = driver->deviceCount, .taskCount = driver->taskCount, .openCount = driver->openCount };
    copyText(information.name, driver->name, sizeof information.name);
    int status = copyToUser(address, &information, sizeof information);
    return status < 0 ? status : 1;
}

int controlDriver(uint32_t operation, UserAddress first, UserAddress second) {
    if (operation == X51DriverAt) return describeDriver((uint32_t)first, second);
    // A driver can do anything: only for those whose computer it is.
    if (currentProcess->user != 0 && currentProcess->user != X51_OWNER) return -X51ErrorNotPermitted;
    if (operation != X51DriverLoad && operation != X51DriverRemove) return -X51ErrorInvalid;
    char *text = kernelAllocate(X51_LONGEST_PATH);
    if (!text) return -X51ErrorOutOfMemory;
    int status = copyTextFromUser(text, first, X51_LONGEST_PATH);
    if (status >= 0) status = operation == X51DriverLoad ? loadDriver(text) : removeDriver(text);
    kernelRelease(text, X51_LONGEST_PATH);
    return status;
}

#else   // There is no cc for this processor, and so no drivers.
int controlDriver(uint32_t operation, UserAddress first, UserAddress second) { (void)operation; (void)first; (void)second; return -X51ErrorNotSupported; }
int openDriverDevice(uint32_t number, DriverDevice **device) { (void)number; (void)device; return -X51ErrorDevice; }
void closeDriverDevice(DriverDevice *device) { (void)device; }
int useDriverDevice(DriverDevice *device, UserAddress address, uint32_t byteCount, uint32_t *position, int isNonblocking, int isWrite) {
    (void)device; (void)address; (void)byteCount; (void)position; (void)isNonblocking; (void)isWrite;
    return -X51ErrorDevice;
}
int driverDeviceReadiness(const DriverDevice *device) { (void)device; return 0; }
#endif
