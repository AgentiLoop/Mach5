// Processes and their threads: making them, running them in turn, putting them to sleep, ending them, and
// the signals between them.
#include "Kernel.h"
#include "ProgramFile.h"

Thread *currentThread;
Process *currentProcess;
Process *allProcesses;
typedef struct {
    Thread idle;
    Thread *running;
    int isPresent;
    uint64_t busyTime;          // that it ran threads other than its idle one or helped others, up to the last change
    enum Reschedule wantsReschedule;
    int willLook;               // idle, but has been told that there is something to do
} ProcessorState;
static ProcessorState processors[PROCESSOR_LIMIT];
static Process idleProcess;
static Thread *firstReady, *lastReady, *endedThreads;
static int32_t nextProcessIdentifier = 1;
static Process *firstProcess;

void initializeProcesses(void) {
    copyText(idleProcess.name, "idle", sizeof idleProcess.name);
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) {
        Thread *idle = &processors[number].idle;
        idle->process = &idleProcess;
        idle->state = X51ProcessReady;
        processors[number].running = idle;
    }
    kernelWasTaken();
    joinProcessors();
}

static ProcessorState *thisProcessor(void) { return &processors[processorNumber()]; }
void kernelWasTaken(void) {
    currentThread = thisProcessor()->running;
    currentProcess = currentThread->process;
}
void joinProcessors(void) { thisProcessor()->isPresent = 1; }

uint32_t processorCount(void) {
    uint32_t count = 0;
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) if (processors[number].isPresent) count++;
    return count;
}

// The processor that runs it at the moment, or PROCESSOR_LIMIT.
static uint32_t processorRunning(const Thread *thread) {
    uint32_t number = 0;
    while (number < PROCESSOR_LIMIT && processors[number].running != thread) number++;
    return number;
}

// MARK: - Running in turn

// Those that have to be on time go before all others, as long as they leave these a quarter of the processors' time.
#define SHARE_PERIOD_MILLISECONDS 100u
#define SHARE_AHEAD_MILLISECONDS 75u
static uint64_t periodStart, timeAhead;     // timeAhead: what those that are not running now have used of the period

static uint64_t timeInPeriod(const Thread *thread, uint64_t now) {
    if (now - periodStart >= ticksFromMilliseconds(SHARE_PERIOD_MILLISECONDS)) { periodStart = now; timeAhead = 0; }
    return now - (thread->startedRunning > periodStart ? thread->startedRunning : periodStart);
}

static int isAhead(const Thread *thread) {
    if (!thread->keepsTime) return 0;
    uint64_t now = readTimeBase(), used = 0;
    if (now - periodStart >= ticksFromMilliseconds(SHARE_PERIOD_MILLISECONDS)) { periodStart = now; timeAhead = 0; }
    for (uint32_t number = 0; number < PROCESSOR_LIMIT; number++) if (processors[number].isPresent && processors[number].running->keepsTime) used += timeInPeriod(processors[number].running, now);
    return timeAhead + used < ticksFromMilliseconds(SHARE_AHEAD_MILLISECONDS) * processorCount();
}

// The line: those ahead, as they came; those that were woken, the last first; those that compute.
static void putInLine(Thread *thread, int goesFirst) {
    thread->state = X51ProcessReady;
    if (goesFirst || isAhead(thread)) {
        Thread *before = NULL, *next = firstReady;
        while (next && isAhead(next)) { before = next; next = next->nextReady; }
        thread->nextReady = next;
        if (before) before->nextReady = thread; else firstReady = thread;
        if (!next) lastReady = thread;
    } else {
        thread->nextReady = NULL;
        if (lastReady) lastReady->nextReady = thread; else firstReady = thread;
        lastReady = thread;
    }
}

static void releaseEndedThreads(void);

static int isFree(uint32_t number) { return processors[number].isPresent && processors[number].running == &processors[number].idle && !processors[number].willLook; }
void wasBusyFor(uint64_t ticks) { thisProcessor()->busyTime += ticks; }
int processorIsIdle(uint32_t number) {
    __asm__ volatile("" ::: "memory");      // not what it was before
    return isFree(number);
}

// Has a processor that is idle see to the line, best this one. 0: they are all busy.
static int findProcessor(void) {
    uint32_t own = processorNumber(), number = own;
    if (!isFree(own) || processorIsSlow(own)) for (number = 0; number < PROCESSOR_LIMIT && !isFree(number); number++) {}       // the fast ones come first
    if (number == PROCESSOR_LIMIT) return 0;
    processors[number].willLook = 1;
    if (number != own) interruptProcessor(number);
    return 1;
}

// MARK: Slow processors, where there are some. They take what the fast ones have no time for, and give it back as soon as one has.

static int fastIsFree(void) {
    for (uint32_t number = 0; number < FAST_PROCESSORS; number++) if (isFree(number)) return 1;
    return 0;
}
// Whether there is a thread in the line for this processor: a slow one leaves those for which a fast one is on its way.
static int hasReady(uint32_t own) {
    const Thread *thread = firstReady;
    if (processorIsSlow(own)) for (uint32_t number = 0; number < FAST_PROCESSORS && thread; number++) if (processors[number].willLook) thread = thread->nextReady;
    return thread != NULL;
}
static int canMove(const ProcessorState *processor) { return processor->isPresent && processor->running != &processor->idle && processor->running->process->addressSpace; }
// A fast one that has nothing to do asks for a thread of a slow one, best one that has to be on time.
static void askSlowOnes(void) {
    uint32_t chosen = PROCESSOR_LIMIT;
    for (uint32_t number = FAST_PROCESSORS; number < PROCESSOR_LIMIT; number++) {
        if (!canMove(&processors[number]) || processors[number].wantsReschedule) continue;
        if (chosen == PROCESSOR_LIMIT || (processors[number].running->keepsTime && !processors[chosen].running->keepsTime)) chosen = number;
    }
    if (chosen == PROCESSOR_LIMIT) return;
    processors[chosen].wantsReschedule = RescheduleTurnIsOver;
    interruptProcessor(chosen);
}

// For one ahead when all are busy: a processor whose thread is not, best this one, has to give it up. 0: there is none.
static int takeProcessor(void) {
    uint32_t own = processorNumber(), number = own;
    ProcessorState *processor = thisProcessor();
    if (isAhead(processor->running) || processor->wantsReschedule || processorIsSlow(own)) {
        for (number = 0; number < FAST_PROCESSORS; number++) {
            processor = &processors[number];
            if (number != own && processor->isPresent && processor->running != &processor->idle && !processor->wantsReschedule && !isAhead(processor->running)) break;
        }
        if (number == FAST_PROCESSORS) return 0;
    }
    processor->wantsReschedule = RescheduleForWoken;
    if (number != own) interruptProcessor(number);
    return 1;
}

static void addReady(Thread *thread, int goesFirst) {
    putInLine(thread, goesFirst);
    if (FAST_PROCESSORS < PROCESSOR_LIMIT && isAhead(thread) && !fastIsFree() && takeProcessor()) return;
    if (findProcessor() || (isAhead(thread) && takeProcessor())) return;
    if (goesFirst && !thisProcessor()->wantsReschedule) thisProcessor()->wantsReschedule = RescheduleForWoken;
}

void endTurn(void) { thisProcessor()->wantsReschedule = RescheduleTurnIsOver; }
enum Reschedule requestedReschedule(void) { return thisProcessor()->wantsReschedule; }

// Runs whoever is first in line, or nobody. The caller has put the current thread where it
// belongs: in the line, asleep, or finished.
static void switchToNext(void) {
    ProcessorState *processor = thisProcessor();
    Thread *previous = currentThread, *next = hasReady(processorNumber()) ? firstReady : NULL;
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
    previous->process->processorTime += now - previous->startedRunning;
    if (previous->keepsTime) { uint64_t used = timeInPeriod(previous, now); timeAhead += used; }     // which may begin a new period
    if (previous != &processor->idle) processor->busyTime += now - previous->startedRunning;
    next->startedRunning = now;
    if (previous->usesFloatingPoint) saveFloatingPoint(&previous->floatingPoint);
    if (next->usesFloatingPoint) loadFloatingPoint(&next->floatingPoint);
    previous->threadPointer = readThreadPointer();
    writeThreadPointer(next->threadPointer);
    if (next->process->addressSpace) useAddressSpace(next->process->addressSpace); else useNoAddressSpace();
    if (next != &processor->idle) useKernelStack(next->kernelStack + KERNEL_STACK_SIZE);
    currentThread = processor->running = next;
    currentProcess = next->process;
    switchStacks(&previous->savedStackPointer, next->savedStackPointer);
}

void yieldProcessor(enum Reschedule reason) {
    ProcessorState *processor = thisProcessor();
    if (processorIsSlow(processorNumber()) && canMove(processor) && fastIsFree()) {
        putInLine(currentThread, 1);
        findProcessor();
        switchToNext();
        return;
    }
    if (!firstReady) { processor->wantsReschedule = RescheduleNot; return; }
    if (currentThread != &processor->idle) {
        if (isAhead(currentThread) && !isAhead(firstReady)) { processor->wantsReschedule = RescheduleNot; return; }     // peers still take turns
        // Whoever makes way for somebody woken goes on right after, not behind all who compute.
        if (reason == RescheduleForWoken) {
            Thread *woken = firstReady;
            firstReady = woken->nextReady;
            if (!firstReady) lastReady = NULL;
            putInLine(currentThread, 1);
            woken->nextReady = firstReady;
            firstReady = woken;
            if (FAST_PROCESSORS < PROCESSOR_LIMIT) findProcessor();     // a slow one for whoever makes way
        } else putInLine(currentThread, 0);
    }
    switchToNext();
}

void runIdleLoop(void) {
    for (;;) {
        thisProcessor()->willLook = 0;
        uint32_t own = processorNumber();
        if (hasReady(own)) { switchToNext(); continue; }
        if (FAST_PROCESSORS < PROCESSOR_LIMIT && !processorIsSlow(own)) askSlowOnes();
        if (processorIsSlow(own) || !helpWithDrawing()) waitForInterrupt();       // a slow one's band would be waited for
    }
}

static uint32_t deliverableSignals(const Thread *thread) {
    return (thread->pendingSignals | (thread == thread->process->mainThread ? thread->process->pendingSignals : 0)) & ~thread->heldSignals;
}
static int mustEnd(const Thread *thread) { return thread->process->isEnding || (thread->process->survivor && thread->process->survivor != thread); }
static int isInterrupted(const Thread *thread) { return deliverableSignals(thread) || mustEnd(thread); }

int sleepOn(const void *channel, int isInterruptible, uint64_t wakeTime) {
    Thread *thread = currentThread;
    if (isInterruptible && isInterrupted(thread)) return -X51ErrorInterrupted;
    thread->state = X51ProcessSleeping;
    thread->waitChannel = channel;
    thread->sleepIsInterruptible = isInterruptible;
    thread->wokenByTimeout = 0;
    thread->wakeTime = wakeTime;
    if (wakeTime) wakeAt(wakeTime);
    switchToNext();
    thread->waitChannel = NULL;
    if (thread->wokenByTimeout) return 1;
    return isInterruptible && isInterrupted(thread) ? -X51ErrorInterrupted : 0;
}

static void wakeThread(Thread *thread) {
    thread->wakeTime = 0;
    addReady(thread, 1);        // whoever was waiting goes before whoever is computing
}

#define EACH_THREAD(thread) for (Process *process = allProcesses; process; process = process->nextProcess) for (Thread *thread = process->threads; thread; thread = thread->nextThread)

void wakeSleepers(const void *channel) {
    EACH_THREAD(thread) if (thread->state == X51ProcessSleeping && thread->waitChannel == channel) wakeThread(thread);
}

void wakeExpiredSleepers(uint64_t now) {
    releaseEndedThreads();
    EACH_THREAD(thread) if (thread->state == X51ProcessSleeping && thread->wakeTime && thread->wakeTime <= now) {
        thread->wokenByTimeout = 1;
        wakeThread(thread);
    }
}

uint64_t nextWakeTime(void) {
    uint64_t next = 0;
    EACH_THREAD(thread) if (thread->state == X51ProcessSleeping && thread->wakeTime && (!next || thread->wakeTime < next)) next = thread->wakeTime;
    return next;
}

// A word of the program's own memory, on which only its own threads wait. The kernel is one at a
// time: nobody can change the word and wake its waiters between the look and the sleep.
int waitOnWord(UserAddress address, uint32_t value, int32_t timeoutMilliseconds) {
    uint32_t now;
    if (address & 3) return -X51ErrorBadAddress;
    int status = copyFromUser(&now, address, sizeof now);
    if (status < 0 || now != value) return status;
    status = sleepOn((const void *)address, 1, timeoutMilliseconds >= 0 ? readTimeBase() + ticksFromMilliseconds((uint32_t)timeoutMilliseconds) : 0);
    return status == 1 ? -X51ErrorTimedOut : status;
}

int wakeWaiters(UserAddress address, uint32_t most) {
    uint32_t count = 0;
    for (Thread *thread = currentProcess->threads; thread && count < most; thread = thread->nextThread) {
        if (thread->state != X51ProcessSleeping || thread->waitChannel != (const void *)address) continue;
        wakeThread(thread);
        count++;
    }
    return (int)count;
}

// MARK: - Making processes

// They could not give up the stacks they were on.
static void releaseEndedThreads(void) {
    while (endedThreads) {
        Thread *thread = endedThreads;
        endedThreads = thread->nextReady;
        releasePages(thread->kernelStack, KERNEL_STACK_ORDER);
        kernelRelease(thread, sizeof *thread);
    }
}

static Thread *createThread(Process *process) {
    releaseEndedThreads();
    Thread *thread = kernelAllocate(sizeof *thread);
    if (!thread) return NULL;
    thread->kernelStack = allocatePages(KERNEL_STACK_ORDER);
    if (!thread->kernelStack) { kernelRelease(thread, sizeof *thread); return NULL; }
    thread->process = process;
    thread->trapFrame = (TrapFrame *)(thread->kernelStack + KERNEL_STACK_SIZE - sizeof(TrapFrame));
    thread->savedStackPointer = prepareFirstSwitch(thread->trapFrame, returnFromTrap);
    Thread **link = &process->threads;
    while (*link) link = &(*link)->nextThread;
    *link = thread;
    process->threadCount++;
    return thread;
}

// It is not run any more, but its stack may still be in use until this processor runs another.
static void discardThread(Thread *thread) {
    Thread **link = &thread->process->threads;
    while (*link != thread) link = &(*link)->nextThread;
    *link = thread->nextThread;
    thread->process->threadCount--;
    thread->state = X51ProcessFinished;
    thread->nextReady = endedThreads;
    endedThreads = thread;
}

static Process *createProcess(void) {
    Process *process = kernelAllocate(sizeof *process);
    if (!process) return NULL;
    process->mainThread = createThread(process);
    if (!process->mainThread) { kernelRelease(process, sizeof *process); return NULL; }
    process->identifier = nextProcessIdentifier++;
    process->processGroup = process->identifier;
    process->nextProcess = allProcesses;
    allProcesses = process;
    return process;
}

static void discardProcess(Process *process) {
    Process **link = &allProcesses;
    while (*link != process) link = &(*link)->nextProcess;
    *link = process->nextProcess;
    if (process->threads) discardThread(process->threads);
    kernelRelease(process, sizeof *process);
}

#define THREAD_LIMIT 256u

int startThread(UserAddress entry, UserAddress stackPointer, UserAddress argument) {
    if (entry >= USER_ADDRESS_LIMIT || stackPointer > USER_ADDRESS_LIMIT) return -X51ErrorBadAddress;
    if (currentProcess->threadCount >= THREAD_LIMIT) return -X51ErrorWouldBlock;
    Thread *thread = createThread(currentProcess);
    if (!thread) return -X51ErrorOutOfMemory;
    prepareProgramFrame(thread->trapFrame, entry, stackPointer & ~(UserAddress)15, 0, argument, 0);
    thread->savedStackPointer = prepareFirstSwitch(thread->trapFrame, returnFromTrap);  // again: the frame went over it
    addReady(thread, 0);
    return 0;
}

// Only the thread that calls it goes on in the child.
int forkProcess(void) {
    Process *parent = currentProcess, *child = createProcess();
    if (!child) return -X51ErrorOutOfMemory;
    Thread *thread = child->mainThread;
    *thread->trapFrame = *currentThread->trapFrame;
    thread->savedStackPointer = prepareFirstSwitch(thread->trapFrame, returnFromTrap);  // again: the copy went over it
    thread->threadPointer = readThreadPointer();
    thread->heldSignals = currentThread->heldSignals;
    setSystemCallResult(thread->trapFrame, 0);
    child->addressSpace = copyAddressSpace(parent->addressSpace);
    if (!child->addressSpace) { discardProcess(child); return -X51ErrorOutOfMemory; }
    child->parent = parent;
    child->processGroup = parent->processGroup;
    child->user = parent->user; child->group = parent->group;
    copyText(child->name, parent->name, sizeof child->name);
    thread->usesFloatingPoint = currentThread->usesFloatingPoint;
    if (thread->usesFloatingPoint) saveFloatingPoint(&thread->floatingPoint);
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
    addReady(thread, 0);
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

// Those that sleep or run elsewhere come to endThreadIfAsked soon.
static void stopOtherThreads(void) {
    for (Thread *thread = currentProcess->threads; thread; thread = thread->nextThread) {
        if (thread == currentThread) continue;
        if (thread->state == X51ProcessSleeping && thread->sleepIsInterruptible) wakeThread(thread);
        uint32_t number = processorRunning(thread);
        if (number != PROCESSOR_LIMIT) interruptProcessor(number);
    }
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

    // The other threads go first; if another one has asked for that already, this is one of them.
    Process *process = currentProcess;
    if (!mustEnd(currentThread)) {
        process->survivor = process->mainThread = currentThread;
        stopOtherThreads();
        while (process->threadCount > 1) sleepOn(&process->threadCount, 0, 0);
        process->survivor = NULL;
    }
    if (mustEnd(currentThread)) { destroyAddressSpace(space); return -X51ErrorInterrupted; }

    // From here on the old program is gone.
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
    currentThread->heldSignals = 0;
    currentThread->keepsTime = 0;
    currentThread->usesFloatingPoint = 0;
    memset(&currentThread->floatingPoint, 0, sizeof currentThread->floatingPoint);
    writeThreadPointer(0);
    prepareProgramFrame(currentThread->trapFrame, registers[0], registers[1], argumentCount, registers[2], registers[3]);
    return 0;
}

static const char *firstProgramPath;

static void firstProcessBody(void) {
    initializeFiles();
    int status = executeProgram(firstProgramPath, 0, 0);
    if (status < 0) panic("cannot run %s: error %d", firstProgramPath, -status);
    enterFrame(currentThread->trapFrame);
}

void endKernelProcess(void) {
    currentProcess->parent = firstProcess;      // which waits for whoever has no other
    exitProcess(0);
}

static Process *createKernelProcess(const char *name, void (*body)(void)) {
    Process *process = createProcess();
    if (!process) panic("no memory for %s", name);
    process->mainThread->savedStackPointer = prepareFirstSwitch(process->mainThread->trapFrame, body);
    copyText(process->name, name, sizeof process->name);
    addReady(process->mainThread, 0);
    return process;
}

Process *startKernelProcess(const char *name, void (*body)(void)) { return createKernelProcess(name, body); }

void startFirstProcess(const char *path) {
    firstProgramPath = path;
    firstProcess = createKernelProcess("starting", firstProcessBody);
}

// MARK: - Ending processes

// What its threads had together goes with the last of them, which is the running one.
static void finishProcess(void) {
    Process *process = currentProcess;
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
        if (other->isFinished) wakeSleepers(firstProcess);
    }
    process->isFinished = 1;
    signalProcess(process->parent, X51SignalChildChanged);
    wakeSleepers(process->parent);
}

static void __attribute__((noreturn)) endThread(void) {
    releaseUsedFile();
    if (currentProcess->threadCount == 1) finishProcess(); else if (currentProcess->survivor) wakeSleepers(&currentProcess->threadCount);
    currentThread->usesFloatingPoint = 0;
    discardThread(currentThread);
    switchToNext();
    panic("a finished thread ran");
}

void endThreadIfAsked(void) { if (mustEnd(currentThread)) endThread(); }

int endOwnThread(UserAddress address) {
    uint32_t nothing = 0;
    if (currentThread == currentProcess->mainThread) return -X51ErrorInvalid;
    if (address && copyToUser(address, &nothing, sizeof nothing) == 0) wakeWaiters(address, 0xFFFFFFFF);
    endThread();
}

void exitProcess(int32_t waitStatus) {
    Process *process = currentProcess;
    if (process == firstProcess) panic("the first process ended with status %d", (int)waitStatus);
    if (!process->isEnding) {       // else another thread was first
        process->isEnding = 1;
        process->waitStatus = waitStatus;
        stopOtherThreads();
    }
    endThread();
}

int waitForChild(int32_t identifier, UserAddress statusAddress, uint32_t options) {
    for (;;) {
        int hasChildren = 0;
        for (Process *process = allProcesses; process; process = process->nextProcess) {
            if (process->parent != currentProcess) continue;
            if (identifier > 0 && process->identifier != identifier) continue;
            if (identifier < -1 && process->processGroup != -identifier) continue;
            hasChildren = 1;
            if (!process->isFinished) continue;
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
    if (!process || !process->addressSpace || process->isEnding || isIgnored(process, signalNumber)) return;
    if (process == firstProcess && process->signalHandlers[signalNumber] == X51_SIGNAL_DEFAULT) return;
    process->pendingSignals |= 1u << signalNumber;
    Thread *thread = process->mainThread;
    if (thread->state == X51ProcessSleeping && thread->sleepIsInterruptible) wakeThread(thread);
    uint32_t number = processorRunning(thread);
    if (number != PROCESSOR_LIMIT && thread != currentThread) interruptProcessor(number);     // it takes the signal on its way out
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
        if (process->isFinished) continue;
        found = 1;
        if (currentProcess->user != 0 && currentProcess->user != process->user) continue;
        permitted = 1;
        if (number) signalProcess(process, number);
    }
    return !found ? -X51ErrorNoSuchProcess : permitted ? 0 : -X51ErrorNotPermitted;
}

// What a handler interrupts, kept on the program's own stack until it returns.
typedef struct { TrapFrame frame; FloatingPointState floatingPoint; uint32_t usesFloatingPoint, heldSignals; } SignalRecord;

void deliverSignals(TrapFrame *frame) {
    Process *process = currentProcess;
    for (uint32_t signals; (signals = deliverableSignals(currentThread));) {
        uint32_t number = (uint32_t)__builtin_ctz(signals), *pending = currentThread->pendingSignals >> number & 1 ? &currentThread->pendingSignals : &process->pendingSignals;
        *pending &= ~(1u << number);
        UserAddress handler = process->signalHandlers[number];
        if (isIgnored(process, number)) continue;
        if (handler == X51_SIGNAL_DEFAULT || number == X51SignalKill) exitProcess((int32_t)number);
        SignalRecord *record = kernelAllocate(sizeof *record);
        if (!record) exitProcess(X51SignalKill);
        record->frame = *frame;
        record->heldSignals = currentThread->heldSignals;
        record->usesFloatingPoint = (uint32_t)currentThread->usesFloatingPoint;
        if (currentThread->usesFloatingPoint) saveFloatingPoint(&record->floatingPoint);
        UserAddress recordAddress = (stackPointerOf(frame) - 256 - sizeof *record) & ~(UserAddress)15;
        int status = copyToUser(recordAddress, record, sizeof *record);
        if (status == 0) status = prepareSignalFrame(frame, recordAddress, handler, number, process->signalTrampoline);
        kernelRelease(record, sizeof *record);
        if (status < 0) exitProcess(X51SignalBadAddress);
        currentThread->heldSignals |= 1u << number;
        return; // one at a time: the next is delivered on the way back into the handler
    }
}

void returnFromSignal(TrapFrame *frame) {
    SignalRecord *record = kernelAllocate(sizeof *record);
    if (!record) exitProcess(X51SignalKill);
    if (copyFromUser(record, signalRecordAddress(frame), sizeof *record) < 0) exitProcess(X51SignalBadAddress);
    currentThread->heldSignals = record->heldSignals & ~(1u << X51SignalKill);
    restoreProgramFrame(frame, &record->frame, currentThread->usesFloatingPoint);
    if (record->usesFloatingPoint && currentThread->usesFloatingPoint) loadFloatingPoint(&record->floatingPoint);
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
        information.state = process->isFinished ? X51ProcessFinished : X51ProcessSleeping;
        uint64_t time = process->processorTime;
        for (const Thread *thread = process->threads; thread; thread = thread->nextThread) {
            if (thread->state == X51ProcessReady) information.state = X51ProcessReady;
            if (processorRunning(thread) != PROCESSOR_LIMIT) time += readTimeBase() - thread->startedRunning;
        }
        information.memoryPages = process->addressSpace ? process->addressSpace->privatePageCount : 0;
        for (uint32_t index = 0; process->addressSpace && index < REGION_LIMIT; index++) {
            const Region *region = &process->addressSpace->regions[index];
            if (region->kind != RegionShared || region->share->creator != process->identifier) continue;
            *(region->share->kind == X51ShareVideo ? &information.videoPages : &information.sharePages) += region->share->byteCount / PAGE_SIZE;
        }
        information.processorMilliseconds = (uint32_t)(time / (timeBaseHertz / 1000));
        copyText(information.name, process->name, sizeof information.name);
        int status = copyToUser(address + count * sizeof information, &information, sizeof information);
        if (status < 0) return status;
        count++;
    }
    return (int)count;
}

int listProcessors(UserAddress address, uint32_t capacity) {
    uint32_t count = 0;
    for (uint32_t number = 0; number < PROCESSOR_LIMIT && count < capacity; number++) {
        const ProcessorState *processor = &processors[number];
        if (!processor->isPresent) continue;
        uint64_t time = processor->busyTime;
        if (processor->running != &processor->idle) time += readTimeBase() - processor->running->startedRunning;
        uint32_t busyMilliseconds = (uint32_t)(time / (timeBaseHertz / 1000));
        int status = copyToUser(address + count * sizeof busyMilliseconds, &busyMilliseconds, sizeof busyMilliseconds);
        if (status < 0) return status;
        count++;
    }
    return (int)count;
}
