// Processes: making them, running them in turn, putting them to sleep, ending them, and
// the signals between them.
#include "Kernel.h"
#include "ProgramFile.h"

Process *currentProcess;
Process *allProcesses;
typedef struct {
    Process idle;
    Process *running;
    int isPresent;
    enum Reschedule wantsReschedule;
    int willLook;               // idle, but has been told that there is something to do
} ProcessorState;
static ProcessorState processors[PROCESSOR_LIMIT];
static Process *firstReady, *lastReady;
static int32_t nextProcessIdentifier = 1;
static Process *firstProcess;

void initializeProcesses(void) {
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) {
        Process *idle = &processors[number].idle;
        copyText(idle->name, "idle", sizeof idle->name);
        idle->state = X51ProcessReady;
        processors[number].running = idle;
    }
    kernelWasTaken();
    joinProcessors();
}

static ProcessorState *thisProcessor(void) { return &processors[processorNumber()]; }
void kernelWasTaken(void) { currentProcess = thisProcessor()->running; }
void joinProcessors(void) { thisProcessor()->isPresent = 1; }

uint32_t processorCount(void) {
    uint32_t count = 0;
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) if (processors[number].isPresent) count++;
    return count;
}

// The processor that runs it at the moment, or PROCESSOR_LIMIT.
static uint32_t processorRunning(const Process *process) {
    uint32_t number = 0;
    while (number < PROCESSOR_LIMIT && processors[number].running != process) number++;
    return number;
}

// MARK: - Running in turn

static void putInLine(Process *process, int goesFirst) {
    process->state = X51ProcessReady;
    if (goesFirst) {
        process->nextReady = firstReady;
        firstReady = process;
        if (!lastReady) lastReady = process;
    } else {
        process->nextReady = NULL;
        if (lastReady) lastReady->nextReady = process; else firstReady = process;
        lastReady = process;
    }
}

static int isFree(uint32_t number) { return processors[number].isPresent && processors[number].running == &processors[number].idle && !processors[number].willLook; }

// Has a processor that is idle see to the line, best this one. 0: they are all busy.
static int findProcessor(void) {
    uint32_t own = processorNumber(), number = own;
    if (!isFree(own)) for (number = 0; number < PROCESSOR_LIMIT && !isFree(number); number++) {}
    if (number == PROCESSOR_LIMIT) return 0;
    processors[number].willLook = 1;
    if (number != own) interruptProcessor(number);
    return 1;
}

static void addReady(Process *process, int goesFirst) {
    putInLine(process, goesFirst);
    if (!findProcessor() && goesFirst && !thisProcessor()->wantsReschedule) thisProcessor()->wantsReschedule = RescheduleForWoken;
}

void endTurn(void) { thisProcessor()->wantsReschedule = RescheduleTurnIsOver; }
enum Reschedule requestedReschedule(void) { return thisProcessor()->wantsReschedule; }

// Runs whoever is first in line, or nobody. The caller has put the current process where it
// belongs: in the line, asleep, or finished.
static void switchToNext(void) {
    ProcessorState *processor = thisProcessor();
    Process *previous = currentProcess, *next = firstReady;
    processor->wantsReschedule = RescheduleNot;
    processor->willLook = 0;
    if (next) {
        firstReady = next->nextReady;
        if (!firstReady) lastReady = NULL;
    } else {
        next = &processor->idle;
    }
    if (next == previous) return;
    uint64_t now = readTimeBase();
    previous->processorTime += now - previous->startedRunning;
    next->startedRunning = now;
    if (previous->usesFloatingPoint) saveFloatingPoint(&previous->floatingPoint);
    if (next->usesFloatingPoint) loadFloatingPoint(&next->floatingPoint);
    if (next->addressSpace) useAddressSpace(next->addressSpace); else useNoAddressSpace();
    if (next != &processor->idle) useKernelStack(next->kernelStack + KERNEL_STACK_SIZE);
    currentProcess = processor->running = next;
    switchStacks(&previous->savedStackPointer, next->savedStackPointer);
}

void yieldProcessor(enum Reschedule reason) {
    ProcessorState *processor = thisProcessor();
    if (!firstReady) { processor->wantsReschedule = RescheduleNot; return; }
    if (currentProcess != &processor->idle) {
        // Whoever makes way for somebody woken goes on right after, not behind all who compute.
        Process *woken = reason == RescheduleForWoken ? firstReady : NULL;
        if (woken) {
            currentProcess->state = X51ProcessReady;
            currentProcess->nextReady = woken->nextReady;
            woken->nextReady = currentProcess;
            if (lastReady == woken) lastReady = currentProcess;
        } else putInLine(currentProcess, 0);
    }
    switchToNext();
}

void runIdleLoop(void) {
    for (;;) {
        thisProcessor()->willLook = 0;
        if (firstReady) switchToNext();
        else waitForInterrupt();
    }
}

static int hasDeliverableSignal(const Process *process) { return process->pendingSignals != 0; }

int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime) {
    if (isInterruptible && hasDeliverableSignal(currentProcess)) return -X51ErrorInterrupted;
    currentProcess->state = X51ProcessSleeping;
    currentProcess->waitChannel = channel;
    currentProcess->sleepIsInterruptible = isInterruptible;
    currentProcess->wokenByTimeout = 0;
    currentProcess->wakeTime = wakeTime;
    if (wakeTime) wakeAt(wakeTime);
    switchToNext();
    currentProcess->waitChannel = NULL;
    if (currentProcess->wokenByTimeout) return 1;
    return isInterruptible && hasDeliverableSignal(currentProcess) ? -X51ErrorInterrupted : 0;
}

static void wakeProcess(Process *process) {
    process->wakeTime = 0;
    addReady(process, 1);       // whoever was waiting goes before whoever is computing
}

void wakeSleepers(const void *channel) {
    for (Process *process = allProcesses; process; process = process->nextProcess) {
        if (process->state == X51ProcessSleeping && process->waitChannel == channel) wakeProcess(process);
    }
}

void wakeExpiredSleepers(uint64_t now) {
    for (Process *process = allProcesses; process; process = process->nextProcess) {
        if (process->state == X51ProcessSleeping && process->wakeTime && process->wakeTime <= now) {
            process->wokenByTimeout = 1;
            wakeProcess(process);
        }
    }
}

uint64_t nextWakeTime(void) {
    uint64_t next = 0;
    for (const Process *process = allProcesses; process; process = process->nextProcess) {
        if (process->state == X51ProcessSleeping && process->wakeTime && (!next || process->wakeTime < next)) next = process->wakeTime;
    }
    return next;
}

// MARK: - Making processes

static Process *createProcess(void) {
    Process *process = kernelAllocate(sizeof *process);
    if (!process) return NULL;
    process->kernelStack = allocatePages(KERNEL_STACK_ORDER);
    if (!process->kernelStack) { kernelRelease(process, sizeof *process); return NULL; }
    process->identifier = nextProcessIdentifier++;
    process->processGroup = process->identifier;
    process->trapFrame = (TrapFrame *)(process->kernelStack + KERNEL_STACK_SIZE - sizeof(TrapFrame));
    process->savedStackPointer = prepareFirstSwitch(process->trapFrame, returnFromTrap);
    process->nextProcess = allProcesses;
    allProcesses = process;
    return process;
}

static void discardProcess(Process *process) {
    Process **link = &allProcesses;
    while (*link != process) link = &(*link)->nextProcess;
    *link = process->nextProcess;
    releasePages(process->kernelStack, KERNEL_STACK_ORDER);
    kernelRelease(process, sizeof *process);
}

int forkProcess(void) {
    Process *parent = currentProcess, *child = createProcess();
    if (!child) return -X51ErrorOutOfMemory;
    *child->trapFrame = *parent->trapFrame;
    child->savedStackPointer = prepareFirstSwitch(child->trapFrame, returnFromTrap); // again: the copy went over it
    setSystemCallResult(child->trapFrame, 0);
    child->addressSpace = copyAddressSpace(parent->addressSpace);
    if (!child->addressSpace) { discardProcess(child); return -X51ErrorOutOfMemory; }
    child->parent = parent;
    child->processGroup = parent->processGroup;
    child->user = parent->user; child->group = parent->group;
    copyText(child->name, parent->name, sizeof child->name);
    child->usesFloatingPoint = parent->usesFloatingPoint;
    if (parent->usesFloatingPoint) saveFloatingPoint(&child->floatingPoint);
    for (int index = 0; index < X51_OPEN_FILE_LIMIT; index++) {
        child->files[index] = parent->files[index];
        child->closesOnExecute[index] = parent->closesOnExecute[index];
        if (child->files[index]) child->files[index]->holdCount++;
    }
    child->workingDirectory = parent->workingDirectory;
    holdNode(child->workingDirectory);
    child->terminal = parent->terminal;
    if (child->terminal) child->terminal->holdCount++;
    memcpy(child->signalHandlers, parent->signalHandlers, sizeof child->signalHandlers);
    child->signalTrampoline = parent->signalTrampoline;
    addReady(child, 0);
    return child->identifier;
}

// MARK: - Programs

#define ARGUMENT_LIMIT 256
#define ARGUMENT_BYTES (64u * 1024)

typedef struct {
    char *text;                 // every string, one after another
    uint32_t textLength, argumentCount, environmentCount;
} ProgramArguments;

static int addArgumentText(ProgramArguments *arguments, const char *text) {
    uint32_t length = (uint32_t)strlen(text) + 1;
    if (arguments->textLength + length > ARGUMENT_BYTES) return -X51ErrorArgumentsTooLong;
    memcpy(arguments->text + arguments->textLength, text, length);
    arguments->textLength += length;
    return 0;
}

static int addArgumentList(ProgramArguments *arguments, UserAddress listAddress, uint32_t *count) {
    for (uint32_t index = 0; listAddress; index++) {
        UserAddress textAddress;
        int status = copyFromUser(&textAddress, listAddress + index * sizeof textAddress, sizeof textAddress);
        if (status < 0) return status;
        if (!textAddress) break;
        if (*count == ARGUMENT_LIMIT) return -X51ErrorArgumentsTooLong;
        status = copyTextFromUser(arguments->text + arguments->textLength, textAddress, ARGUMENT_BYTES - arguments->textLength);
        if (status < 0) return status == -X51ErrorNameTooLong ? -X51ErrorArgumentsTooLong : status;
        arguments->textLength += (uint32_t)status + 1;
        (*count)++;
    }
    return 0;
}

static int loadSegments(AddressSpace *space, Location location, const struct ElfHeader *header) {
    UserAddress highestEnd = USER_IMAGE_START;
    for (uint32_t index = 0; index < header->programHeaderCount; index++) {
        struct ElfProgramHeader segment;
        int status = readVolumeNode(location, (uint32_t)header->programHeaderOffset + index * header->programHeaderSize, &segment, sizeof segment);
        if (status != (int)sizeof segment) return -X51ErrorNotExecutable;
        if (segment.type != ELF_SEGMENT_LOADED || segment.memorySize == 0) continue;
        UserAddress start = segment.virtualAddress, end = start + segment.memorySize;
        if (start < USER_IMAGE_START || end < start || end > USER_SHARE_START || segment.fileSize > segment.memorySize) return -X51ErrorNotExecutable;
        status = addRegion(space, RegionPrivate, start & ~PAGE_MASK, ROUND_UP_TO_PAGE(end), NULL);
        if (status < 0) return status;
        for (uint32_t loaded = 0; loaded < segment.fileSize;) {
            UserAddress address = start + loaded;
            uint32_t portion = PAGE_SIZE - (uint32_t)(address & PAGE_MASK);
            if (portion > segment.fileSize - loaded) portion = (uint32_t)segment.fileSize - loaded;
            uint8_t *page = pageForAddress(space, address, 1);
            if (!page) return -X51ErrorOutOfMemory;
            status = readVolumeNode(location, (uint32_t)segment.offset + loaded, page + (address & PAGE_MASK), portion);
            if (status < 0) return status;
            if ((uint32_t)status != portion) return -X51ErrorNotExecutable;
            makeExecutable(page + (address & PAGE_MASK), portion);
            loaded += portion;
        }
        if (end > highestEnd) highestEnd = end;
    }
    space->heapStart = space->heapEnd = ROUND_UP_TO_PAGE(highestEnd);
    int status = addRegion(space, RegionPrivate, space->heapStart, space->heapStart + PAGE_SIZE, NULL);
    if (status == 0) status = addRegion(space, RegionPrivate, USER_STACK_TOP - USER_STACK_LIMIT, USER_STACK_TOP, NULL);
    return status;
}

static int putOnStack(AddressSpace *space, UserAddress address, const void *source, uint32_t byteCount) {
    const uint8_t *from = source;
    while (byteCount) {
        uint32_t portion = PAGE_SIZE - (uint32_t)(address & PAGE_MASK);
        if (portion > byteCount) portion = byteCount;
        uint8_t *page = pageForAddress(space, address, 1);
        if (!page) return -X51ErrorOutOfMemory;
        memcpy(page + (address & PAGE_MASK), from, portion);
        address += portion; from += portion; byteCount -= portion;
    }
    return 0;
}

// Strings at the top of the stack, below them argv and envp, below them a first frame.
static int prepareStack(AddressSpace *space, const ProgramArguments *arguments, UserAddress *stackPointer, UserAddress *argumentList, UserAddress *environmentList) {
    UserAddress textAddress = ((UserAddress)USER_STACK_TOP - arguments->textLength) & ~(UserAddress)15;
    uint32_t count = arguments->argumentCount + arguments->environmentCount + 2;
    UserAddress listAddress = (textAddress - count * sizeof(UserAddress)) & ~(UserAddress)15;
    int status = putOnStack(space, textAddress, arguments->text, arguments->textLength);
    uint32_t position = 0;
    UserAddress slot = listAddress;
    *argumentList = slot;
    for (uint32_t index = 0; index < count && status == 0; index++) {
        UserAddress pointer = 0;
        if (index == arguments->argumentCount) *environmentList = slot + sizeof pointer;
        else if (index != count - 1) {
            pointer = textAddress + position;
            position += (uint32_t)strlen(arguments->text + position) + 1;
        }
        status = putOnStack(space, slot, &pointer, sizeof pointer);
        slot += sizeof pointer;
    }
    *stackPointer = listAddress - 16;
    return status;
}

// Builds the program at `path` into a new address space. `depth` counts scripts' interpreters.
static int buildProgram(const char *path, UserAddress argumentsAddress, UserAddress environmentAddress, ProgramArguments *arguments,
                        AddressSpace **result, UserAddress registers[4]) {
    Location location;
    StrataNodeInformation information;
    char interpreter[256] = "";
    int status = openVolumeNode(path, &location, &information);
    if (status < 0) return status;
    status = -X51ErrorAccessDenied;
    if ((information.mode & STRATA_KIND_MASK) != STRATA_KIND_FILE || !(information.mode & 0111) || mayAccess(&information, 1) < 0) goto finished;

    struct ElfHeader header;
    status = readVolumeNode(location, 0, &header, sizeof header);
    if (status >= 2 && header.identification[0] == '#' && header.identification[1] == '!') {
        // A script: run its interpreter with the script's path as the first argument.
        status = readVolumeNode(location, 2, interpreter, sizeof interpreter - 1);
        if (status < 0) goto finished;
        interpreter[status] = 0;
        char *start = interpreter;
        while (*start == ' ') start++;
        char *end = start;
        while (*end && *end != '\n' && *end != ' ') end++;
        *end = 0;
        status = addArgumentText(arguments, start);
        if (status == 0) status = addArgumentText(arguments, path);
        if (status < 0) goto finished;
        arguments->argumentCount = 2;
        if (argumentsAddress) argumentsAddress += sizeof(UserAddress); // the script's own name for itself
        releaseNode(location);
        status = openVolumeNode(start, &location, &information);
        if (status < 0) return status;
        status = readVolumeNode(location, 0, &header, sizeof header);
    }
    if (status < 0) goto finished;
    status = -X51ErrorNotExecutable;
    if (!isProgramFile(&header)) goto finished;

    if (argumentsAddress) status = addArgumentList(arguments, argumentsAddress, &arguments->argumentCount);
    else if (arguments->argumentCount == 0) { status = addArgumentText(arguments, path); arguments->argumentCount = 1; }
    else status = 0;
    if (status == 0) status = addArgumentList(arguments, environmentAddress, &arguments->environmentCount);
    if (status < 0) goto finished;

    AddressSpace *space = createAddressSpace();
    status = -X51ErrorOutOfMemory;
    if (!space) goto finished;
    status = loadSegments(space, location, &header);
    if (status == 0) status = prepareStack(space, arguments, &registers[1], &registers[2], &registers[3]);
    if (status < 0) { destroyAddressSpace(space); goto finished; }
    registers[0] = header.entry;
    *result = space;
finished:
    releaseNode(location);
    return status;
}

int executeProgram(const char *path, UserAddress argumentsAddress, UserAddress environmentAddress) {
    ProgramArguments arguments = { kernelAllocate(ARGUMENT_BYTES), 0, 0, 0 };
    if (!arguments.text) return -X51ErrorOutOfMemory;
    AddressSpace *space = NULL;
    UserAddress registers[4];
    int status = buildProgram(path, argumentsAddress, environmentAddress, &arguments, &space, registers);
    uint32_t argumentCount = arguments.argumentCount;
    kernelRelease(arguments.text, ARGUMENT_BYTES);
    if (status < 0) return status;

    // From here on the old program is gone.
    Process *process = currentProcess;
    AddressSpace *oldSpace = process->addressSpace;
    process->addressSpace = space;
    useAddressSpace(space);
    if (oldSpace) destroyAddressSpace(oldSpace);
    const char *name = path;
    for (const char *character = path; *character; character++) if (*character == '/' && character[1]) name = character + 1;
    copyText(process->name, name, sizeof process->name);
    for (int index = 0; index < X51_OPEN_FILE_LIMIT; index++) {
        if (process->files[index] && process->closesOnExecute[index]) { releaseFile(process->files[index]); process->files[index] = NULL; }
    }
    for (int number = 0; number < X51SignalLimit; number++) if (process->signalHandlers[number] != X51_SIGNAL_IGNORE) process->signalHandlers[number] = X51_SIGNAL_DEFAULT;
    process->usesFloatingPoint = 0;
    memset(&process->floatingPoint, 0, sizeof process->floatingPoint);
    prepareProgramFrame(process->trapFrame, registers[0], registers[1], argumentCount, registers[2], registers[3]);
    return 0;
}

static const char *firstProgramPath;

static void firstProcessBody(void) {
    initializeFiles();
    int status = executeProgram(firstProgramPath, 0, 0);
    if (status < 0) panic("cannot run %s: error %d", firstProgramPath, -status);
    enterFrame(currentProcess->trapFrame);
}

void endKernelProcess(void) {
    currentProcess->parent = firstProcess;      // which waits for whoever has no other
    exitProcess(0);
}

static Process *createKernelProcess(const char *name, void (*body)(void)) {
    Process *process = createProcess();
    if (!process) panic("no memory for %s", name);
    process->savedStackPointer = prepareFirstSwitch(process->trapFrame, body);
    copyText(process->name, name, sizeof process->name);
    addReady(process, 0);
    return process;
}

Process *startKernelProcess(const char *name, void (*body)(void)) { return createKernelProcess(name, body); }

void startFirstProcess(const char *path) {
    firstProgramPath = path;
    firstProcess = createKernelProcess("starting", firstProcessBody);
}

// MARK: - Ending processes

void exitProcess(int32_t waitStatus) {
    Process *process = currentProcess;
    if (process == firstProcess) panic("the first process ended with status %d", (int)waitStatus);
    releaseDisplay(process);
    closeAllFiles(process);
    releaseNode(process->workingDirectory);
    if (process->terminal) {
        Terminal *terminal = process->terminal;
        process->terminal = NULL;
        releaseTerminal(terminal);
    }
    AddressSpace *space = process->addressSpace;
    process->addressSpace = NULL;
    if (space) destroyAddressSpace(space);
    for (Process *other = allProcesses; other; other = other->nextProcess) {
        if (other->parent != process) continue;
        other->parent = firstProcess;
        if (other->state == X51ProcessFinished) wakeSleepers(firstProcess);
    }
    process->usesFloatingPoint = 0;
    process->waitStatus = waitStatus;
    process->state = X51ProcessFinished;
    signalProcess(process->parent, X51SignalChildChanged);
    wakeSleepers(process->parent);
    switchToNext();
    panic("a finished process ran");
}

int waitForChild(int32_t identifier, UserAddress statusAddress, uint32_t options) {
    for (;;) {
        int hasChildren = 0;
        for (Process *process = allProcesses; process; process = process->nextProcess) {
            if (process->parent != currentProcess) continue;
            if (identifier > 0 && process->identifier != identifier) continue;
            if (identifier < -1 && process->processGroup != -identifier) continue;
            hasChildren = 1;
            if (process->state != X51ProcessFinished) continue;
            int32_t childIdentifier = process->identifier, waitStatus = process->waitStatus;
            if (statusAddress) {
                int status = copyToUser(statusAddress, &waitStatus, 4);
                if (status < 0) return status;
            }
            discardProcess(process);
            return childIdentifier;
        }
        if (!hasChildren) return -X51ErrorNoChildren;
        if (options & X51_WAIT_WITHOUT_BLOCKING) return 0;
        int status = sleepOn(currentProcess, 1, 0);
        if (status < 0) return status;
    }
}

// MARK: - Signals

static int isIgnored(const Process *process, uint32_t number) {
    UserAddress handler = process->signalHandlers[number];
    if (handler == X51_SIGNAL_IGNORE) return 1;
    return handler == X51_SIGNAL_DEFAULT && (number == X51SignalChildChanged || number == X51SignalWindowChanged);
}

void signalProcess(Process *process, uint32_t signalNumber) {
    if (!process || !process->addressSpace || process->state == X51ProcessFinished || isIgnored(process, signalNumber)) return;
    if (process == firstProcess && process->signalHandlers[signalNumber] == X51_SIGNAL_DEFAULT) return;
    process->pendingSignals |= 1u << signalNumber;
    if (process->state == X51ProcessSleeping && process->sleepIsInterruptible) wakeProcess(process);
    uint32_t number = processorRunning(process);
    if (number != PROCESSOR_LIMIT && process != currentProcess) interruptProcessor(number);     // it takes the signal on its way out
}

void signalProcessGroup(int32_t processGroup, uint32_t number) {
    if (processGroup <= 0) return;
    for (Process *process = allProcesses; process; process = process->nextProcess) if (process->processGroup == processGroup) signalProcess(process, number);
}

int sendSignal(int32_t identifier, uint32_t number) {
    if (number >= X51SignalLimit) return -X51ErrorInvalid;
    int found = 0, permitted = 0;
    for (Process *process = allProcesses; process; process = process->nextProcess) {
        if (identifier > 0 ? process->identifier != identifier : process->processGroup != (identifier == 0 ? currentProcess->processGroup : -identifier)) continue;
        if (process->state == X51ProcessFinished) continue;
        found = 1;
        if (currentProcess->user != 0 && currentProcess->user != process->user) continue;
        permitted = 1;
        if (number) signalProcess(process, number);
    }
    return !found ? -X51ErrorNoSuchProcess : permitted ? 0 : -X51ErrorNotPermitted;
}

// What a handler interrupts, kept on the program's own stack until it returns.
typedef struct { TrapFrame frame; FloatingPointState floatingPoint; uint32_t usesFloatingPoint; } SignalRecord;

void deliverSignals(TrapFrame *frame) {
    Process *process = currentProcess;
    while (process->pendingSignals) {
        uint32_t number = (uint32_t)__builtin_ctz(process->pendingSignals);
        process->pendingSignals &= ~(1u << number);
        UserAddress handler = process->signalHandlers[number];
        if (isIgnored(process, number)) continue;
        if (handler == X51_SIGNAL_DEFAULT || number == X51SignalKill) exitProcess((int32_t)number);
        SignalRecord *record = kernelAllocate(sizeof *record);
        if (!record) exitProcess(X51SignalKill);
        record->frame = *frame;
        record->usesFloatingPoint = (uint32_t)process->usesFloatingPoint;
        if (process->usesFloatingPoint) saveFloatingPoint(&record->floatingPoint);
        UserAddress recordAddress = (stackPointerOf(frame) - 256 - sizeof *record) & ~(UserAddress)15;
        int status = copyToUser(recordAddress, record, sizeof *record);
        if (status == 0) status = prepareSignalFrame(frame, recordAddress, handler, number, process->signalTrampoline);
        kernelRelease(record, sizeof *record);
        if (status < 0) exitProcess(X51SignalBadAddress);
        return; // one at a time: the next is delivered on the way back into the handler
    }
}

void returnFromSignal(TrapFrame *frame) {
    SignalRecord *record = kernelAllocate(sizeof *record);
    if (!record) exitProcess(X51SignalKill);
    if (copyFromUser(record, signalRecordAddress(frame), sizeof *record) < 0) exitProcess(X51SignalBadAddress);
    restoreProgramFrame(frame, &record->frame, currentProcess->usesFloatingPoint);
    if (record->usesFloatingPoint && currentProcess->usesFloatingPoint) loadFloatingPoint(&record->floatingPoint);
    kernelRelease(record, sizeof *record);
}

int listProcesses(UserAddress address, uint32_t capacity) {
    uint32_t count = 0;
    for (Process *process = allProcesses; process && count < capacity; process = process->nextProcess) {
        struct X51ProcessInformation information;
        memset(&information, 0, sizeof information);
        information.process = process->identifier;
        information.parent = process->parent ? process->parent->identifier : 0;
        information.group = process->processGroup;
        information.user = process->user;
        information.state = process->state;
        information.memoryPages = process->addressSpace ? process->addressSpace->privatePageCount : 0;
        for (uint32_t index = 0; process->addressSpace && index < REGION_LIMIT; index++) {
            const Region *region = &process->addressSpace->regions[index];
            if (region->kind != RegionShared || region->share->creator != process->identifier) continue;
            *(region->share->kind == X51ShareVideo ? &information.videoPages : &information.sharePages) += region->share->byteCount / PAGE_SIZE;
        }
        uint64_t time = process->processorTime;
        if (processorRunning(process) != PROCESSOR_LIMIT) time += readTimeBase() - process->startedRunning;
        information.processorMilliseconds = (uint32_t)(time / (timeBaseHertz / 1000));
        copyText(information.name, process->name, sizeof information.name);
        int status = copyToUser(address + count * sizeof information, &information, sizeof information);
        if (status < 0) return status;
        count++;
    }
    return (int)count;
}
