// The system calls, sent on to where they are carried out, and the way back to a program.
#include "Kernel.h"

static int systemInformation(UserAddress address) {
    struct X51SystemInformation information;
    memset(&information, 0, sizeof information);
    copyText(information.systemName, "X51", sizeof information.systemName);
    copyText(information.release, "1.0", sizeof information.release);
    copyText(information.machine, boardName, sizeof information.machine);
    copyText(information.hostName, boardHostName, sizeof information.hostName);
    information.memoryBytes = memorySize;
    information.freeMemoryBytes = (uint64_t)freePageCount() * PAGE_SIZE;
    if (!ONE_MEMORY) {
        information.videoBytes = videoMemorySize();
        information.freeVideoBytes = information.videoBytes - usedVideoBytes();
    }
    information.processorMegahertz = processorMegahertz();
    information.startHoldMilliseconds = startHoldMilliseconds();
    readSerialNumber(information.serialNumber);
    for (Process *process = allProcesses; process; process = process->nextProcess) information.processCount++;
    return copyToUser(address, &information, sizeof information);
}

// The board is only asked for the date if somebody wants it: that takes a hundred times as long as the rest.
static int readClock(UserAddress address, int isUptimeOnly) {
    uint64_t microseconds = readTimeBase() / (timeBaseHertz / 1000000);
    struct X51Clock clock = { isUptimeOnly ? 0 : wallClockSeconds(), (uint32_t)(microseconds / 1000000), (uint32_t)(microseconds % 1000000) };
    return copyToUser(address, &clock, sizeof clock);
}

#define LARGEST_CLOCK_OFFSET (15 * 3600)

static int sleepFor(uint32_t milliseconds) {
    static const char sleepers;
    if (milliseconds == 0) { yieldProcessor(RescheduleTurnIsOver); return 0; }
    int status = sleepOn(&sleepers, 1, readTimeBase() + ticksFromMilliseconds(milliseconds));
    return status < 0 ? status : 0;
}

static int processIdentity(uint32_t which) {
    switch (which) {
    case X51IdentityProcess: return currentProcess->identifier;
    case X51IdentityParent: return currentProcess->parent ? currentProcess->parent->identifier : 0;
    case X51IdentityUser: return (int)currentProcess->user;
    case X51IdentityGroup: return (int)currentProcess->group;
    case X51IdentityProcessGroup: return currentProcess->processGroup;
    case X51IdentityProcessorCount: return (int)processorCount();
    default: return -X51ErrorInvalid;
    }
}

static int setIdentity(uint32_t user, uint32_t group) {
    if (currentProcess->user != 0 && (user != currentProcess->user || group != currentProcess->group)) return -X51ErrorNotPermitted;
    currentProcess->user = user;
    currentProcess->group = group;
    return 0;
}

static int setProcessGroup(int32_t identifier, int32_t processGroup) {
    if (processGroup < 0) return -X51ErrorInvalid;
    for (Process *process = allProcesses; process; process = process->nextProcess) {
        if (process->identifier != (identifier ? identifier : currentProcess->identifier)) continue;
        if (process != currentProcess && process->parent != currentProcess) return -X51ErrorNotPermitted;
        process->processGroup = processGroup ? processGroup : process->identifier;
        return 0;
    }
    return -X51ErrorNoSuchProcess;
}

static int setSignalAction(uint32_t number, UserAddress handler, UserAddress trampoline) {
    if (number == 0 || number >= X51SignalLimit || number == X51SignalKill) return -X51ErrorInvalid;
    if (handler > X51_SIGNAL_IGNORE && handler >= USER_ADDRESS_LIMIT) return -X51ErrorBadAddress;
    currentProcess->signalHandlers[number] = handler;
    if (trampoline) currentProcess->signalTrampoline = trampoline;
    return 0;
}

static intptr_t createMappedShare(uint32_t byteCount, uint32_t kind, UserAddress identifierAddress) {
    Share *share;
    UserAddress address;
    int status = createShare(byteCount, kind, &share);
    if (status < 0) return status;
    uint32_t identifier = share->identifier;
    holdShare(share);
    status = mapShare(currentProcess->addressSpace, share, &address);
    if (status == 0) status = copyToUser(identifierAddress, &identifier, 4);
    releaseShare(share);
    return status < 0 ? status : (intptr_t)address;
}

static intptr_t mapExistingShare(uint32_t identifier) {
    UserAddress address;
    Share *share = findShare(identifier);
    if (!share) return -X51ErrorNotFound;
    int status = mapShare(currentProcess->addressSpace, share, &address);
    return status < 0 ? status : (intptr_t)address;
}

static int executeCall(UserAddress pathAddress, UserAddress arguments, UserAddress environment) {
    char *path = kernelAllocate(X51_LONGEST_PATH);
    if (!path) return -X51ErrorOutOfMemory;
    int status = copyTextFromUser(path, pathAddress, X51_LONGEST_PATH);
    if (status >= 0) status = executeProgram(path, arguments, environment);
    kernelRelease(path, X51_LONGEST_PATH);
    return status;
}

static intptr_t growHeapCall(intptr_t difference) {
    UserAddress oldEnd;
    int status = growHeap(currentProcess->addressSpace, difference, &oldEnd);
    return status < 0 ? status : (intptr_t)oldEnd;
}

static int switchPowerCall(uint32_t action) {
    if (action == X51PowerAllProcessors) { startOtherProcessors(1); return 0; }
    if (action != X51PowerOff && action != X51PowerRestart) return -X51ErrorInvalid;
    synchronizeVolume();
    switchPower(action);
}

static int updateCall(uint32_t operation, uint32_t sector, uint32_t count, UserAddress address) {
    if (currentProcess->user != 0) return -X51ErrorNotPermitted;
    if (operation == X51UpdateGetState) {
        struct X51UpdateState state = { .sectorCount = startSectorCount() };
        state.isTrial = (uint32_t)isTrialStart(&state.secondsLeft);
        return copyToUser(address, &state, sizeof state);
    }
    if (operation == X51UpdateTry) return prepareTrial();
    if (operation == X51UpdateKeep) {
        int status = keepNewSystem();
        if (status == 0) keepTrial();
        return status;
    }
    if ((operation != X51UpdateRead && operation != X51UpdateWrite) || count == 0 || count > X51_UPDATE_SECTORS) return -X51ErrorInvalid;
    uint8_t *memory = kernelAllocate(count * 512);
    if (!memory) return -X51ErrorOutOfMemory;
    int isWrite = operation == X51UpdateWrite, status = isWrite ? copyFromUser(memory, address, count * 512) : 0;
    if (status >= 0) status = transferStartSectors(sector, count, memory, isWrite);
    if (status >= 0 && !isWrite) status = copyToUser(address, memory, count * 512);
    kernelRelease(memory, count * 512);
    return status;
}

void handleSystemCall(TrapFrame *frame) {
    uintptr_t a = systemCallArgument(frame, 0), b = systemCallArgument(frame, 1), c = systemCallArgument(frame, 2), d = systemCallArgument(frame, 3);
    intptr_t result;
    switch (systemCallNumber(frame)) {
    case X51CallExit: exitProcess((int32_t)((a & 0xFF) << 8));
    case X51CallFork: result = forkProcess(); break;
    case X51CallExecute:
        result = executeCall(a, b, c);
        if (result == 0) return;    // the frame is the new program's
        break;
    case X51CallWait: result = waitForChild((int32_t)a, b, (uint32_t)c); break;
    case X51CallProcessIdentity: result = processIdentity((uint32_t)a); break;
    case X51CallSendSignal: result = sendSignal((int32_t)a, (uint32_t)b); break;
    case X51CallSetSignalAction: result = setSignalAction((uint32_t)a, b, c); break;
    case X51CallReturnFromSignal: returnFromSignal(frame); return;
    case X51CallSetIdentity: result = setIdentity((uint32_t)a, (uint32_t)b); break;
    case X51CallSetProcessGroup: result = setProcessGroup((int32_t)a, (int32_t)b); break;
    case X51CallListProcesses: result = listProcesses(a, (uint32_t)b); break;
    case X51CallOpen: result = openFile(a, (uint32_t)b, (uint32_t)c); break;
    case X51CallClose: result = closeDescriptor((int32_t)a); break;
    case X51CallRead: result = readDescriptor((int32_t)a, b, (uint32_t)c); break;
    case X51CallWrite: result = writeDescriptor((int32_t)a, b, (uint32_t)c); break;
    case X51CallSeek: result = seekDescriptor((int32_t)a, (int32_t)b, (uint32_t)c); break;
    case X51CallDuplicate: result = duplicateDescriptor((int32_t)a, (int32_t)b); break;
    case X51CallPipe: result = openPipe(a); break;
    case X51CallFileInformation: result = fileInformation(a, b, (uint32_t)c); break;
    case X51CallDescriptorInformation: result = descriptorInformation((int32_t)a, b); break;
    case X51CallReadDirectory: result = readDirectory((int32_t)a, b, (uint32_t)c); break;
    case X51CallMakeDirectory: result = makeDirectory(a, (uint32_t)b); break;
    case X51CallRemove: result = removeName(a, (uint32_t)b); break;
    case X51CallRename: result = renameFile(a, b); break;
    case X51CallLink: result = linkFile(a, b); break;
    case X51CallMakeSymbolicLink: result = makeSymbolicLink(a, b); break;
    case X51CallReadSymbolicLink: result = readSymbolicLink(a, b, (uint32_t)c); break;
    case X51CallSetWorkingDirectory: result = setWorkingDirectory(a); break;
    case X51CallWorkingDirectory: result = workingDirectory(a, (uint32_t)b); break;
    case X51CallResizeFile: result = resizeFile((int32_t)a, (uint32_t)b); break;
    case X51CallSetPermissions: result = setFilePermissions(a, (uint32_t)b); break;
    case X51CallSetOwner: result = setFileOwner(a, (uint32_t)b, (uint32_t)c); break;
    case X51CallSetModifiedTime: result = setFileModifiedTime(a, (uint32_t)b); break;
    case X51CallGetAttribute: result = getFileAttribute(a, b, c, (uint32_t)d); break;
    case X51CallSetAttribute: result = setFileAttribute(a, b, c, (uint32_t)d); break;
    case X51CallRemoveAttribute: result = removeFileAttribute(a, b); break;
    case X51CallListAttributes: result = listFileAttributes(a, b, (uint32_t)c); break;
    case X51CallChangeLayer: result = changeLayer((uint32_t)a, b); break;
    case X51CallLayerAt: result = layerAt((uint32_t)a, b); break;
    case X51CallVolumeInformation: result = volumeInformation(a); break;
    case X51CallSynchronize: result = synchronize(); break;
    case X51CallVerifyVolume: result = verifyVolume(a); break;
    case X51CallGrowHeap: result = growHeapCall((intptr_t)a); break;
    case X51CallForgetMemory: result = forgetMemory(currentProcess->addressSpace, a, b); break;
    case X51CallMapMemory: { UserAddress address; int status = mapMemory(currentProcess->addressSpace, a, &address); result = status < 0 ? status : (intptr_t)address; break; }
    case X51CallUnmapMemory: result = unmapMemory(currentProcess->addressSpace, a); break;
    case X51CallCreateShare: result = createMappedShare((uint32_t)a, (uint32_t)b, c); break;
    case X51CallMapShare: result = mapExistingShare((uint32_t)a); break;
    case X51CallUnmapShare: result = unmapShare(currentProcess->addressSpace, a); break;
    case X51CallClock: result = readClock(a, b != 0); break;
    case X51CallSleep: result = sleepFor((uint32_t)a); break;
    case X51CallPoll: result = pollDescriptors(a, (uint32_t)b, (int32_t)c); break;
    case X51CallTerminalControl: result = terminalControl((int32_t)a, (uint32_t)b, c); break;
    case X51CallOpenTerminalPair: result = openTerminalPair(a); break;
    case X51CallPublishPort: result = publishPort(a); break;
    case X51CallConnectPort: result = connectPort(a); break;
    case X51CallAcceptPort: result = acceptPort((int32_t)a, (uint32_t)b); break;
    case X51CallDraw: result = drawCommands(a, (uint32_t)b); break;
    case X51CallDisplayControl: result = controlDisplay((uint32_t)a, b); break;
    case X51CallPower: result = switchPowerCall((uint32_t)a); break;
    case X51CallSystemInformation: result = systemInformation(a); break;
    case X51CallControlDriver: result = controlDriver((uint32_t)a, b, c); break;
    case X51CallOpenConnection: result = openConnectionFile((uint32_t)a, (uint32_t)b, (uint32_t)c, (uint32_t)d); break;
    case X51CallControlNetwork: result = controlNetwork((uint32_t)a, b); break;
    case X51CallStartThread: result = startThread(a, b, c); break;
    case X51CallEndThread: result = endOwnThread(a); break;
    case X51CallWaitOnWord: result = waitOnWord(a, (uint32_t)b, (int32_t)c); break;
    case X51CallWakeWaiters: result = wakeWaiters(a, (uint32_t)b); break;
    case X51CallListProcessors: result = listProcessors(a, (uint32_t)b); break;
    case X51CallKeepTime: currentThread->keepsTime = a != 0; result = 0; break;
    case X51CallSetClock: result = (uint32_t)b >= 1000 || (int32_t)c < -LARGEST_CLOCK_OFFSET || (int32_t)c > LARGEST_CLOCK_OFFSET ? -X51ErrorInvalid : setUniversalClock((uint32_t)a, (uint32_t)b, (int32_t)c); break;
    case X51CallControlUpdate: result = updateCall((uint32_t)a, (uint32_t)b, (uint32_t)c, d); break;
    default: result = -X51ErrorNotSupported;
    }
    releaseUsedFile();
    setSystemCallResult(frame, result);
}

void faultInProgram(TrapFrame *frame, uint32_t number, const char *what) {
    if (currentProcess->signalHandlers[number] == X51_SIGNAL_DEFAULT) {
        kernelPrint("%s (%d): %s at %p, data address %p, called from %p\n", currentProcess->name, (int)currentProcess->identifier, what,
                    (void *)frame->programCounter, (void *)frame->dataAddress, (void *)returnAddressOf(frame));
    } else if ((currentThread->pendingSignals | currentThread->heldSignals) & 1u << number) {     // in its own handler, too
        exitProcess((int32_t)number);
    }
    currentThread->pendingSignals |= 1u << number;
}

void prepareToLeaveKernel(TrapFrame *frame) {
    enum Reschedule reason = requestedReschedule();
    if (reason) yieldProcessor(reason);
    endThreadIfAsked();
    deliverSignals(frame);
}

void kernelMain(void) {
    initializeMemory();
    kernelPrint("X51 1.0\n");
    initializeTranslation();
    initializeProcesses();
    initializeDevices();
    initializeTerminals();
    startFirstProcess("/System/Programs/init");
    startNetwork();
    startOtherProcessors(0);
    runIdleLoop();
}
