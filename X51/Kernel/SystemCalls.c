// Every way into the kernel meets here: traps are sorted, system calls sent on.
#include "Kernel.h"

static int systemInformation(uint32_t address) {
    struct X51SystemInformation information;
    memset(&information, 0, sizeof information);
    copyText(information.systemName, "X51", sizeof information.systemName);
    copyText(information.release, "1.0", sizeof information.release);
    copyText(information.machine, "Mach5 PowerPC 750", sizeof information.machine);
    copyText(information.hostName, "mach5", sizeof information.hostName);
    information.memoryBytes = memorySize;
    information.freeMemoryBytes = freePageCount() * PAGE_SIZE;
    information.videoBytes = readBoardRegister(PRISM_BASE, PRISM_MEMORY_SIZE);
    information.freeVideoBytes = information.videoBytes - usedVideoBytes();
    information.processorHertz = readBoardRegister(KEYSTONE_BASE, KEYSTONE_CORE_HERTZ);
    for (Process *process = allProcesses; process; process = process->nextProcess) information.processCount++;
    return copyToUser(address, &information, sizeof information);
}

static int readClock(uint32_t address) {
    uint64_t microseconds = readTimeBase() / (timeBaseHertz / 1000000);
    struct X51Clock clock = { readBoardRegister(KEYSTONE_BASE, KEYSTONE_WALL_CLOCK), (uint32_t)(microseconds / 1000000), (uint32_t)(microseconds % 1000000) };
    return copyToUser(address, &clock, sizeof clock);
}

static int sleepFor(uint32_t milliseconds) {
    static const char sleepers;
    if (milliseconds == 0) { yieldProcessor(); return 0; }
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

static int setSignalAction(uint32_t number, uint32_t handler, uint32_t trampoline) {
    if (number == 0 || number >= X51SignalLimit || number == X51SignalKill) return -X51ErrorInvalid;
    if (handler > X51_SIGNAL_IGNORE && handler >= USER_ADDRESS_LIMIT) return -X51ErrorBadAddress;
    currentProcess->signalHandlers[number] = handler;
    if (trampoline) currentProcess->signalTrampoline = trampoline;
    return 0;
}

static int createMappedShare(uint32_t byteCount, uint32_t kind, uint32_t identifierAddress) {
    Share *share;
    uint32_t address;
    int status = createShare(byteCount, kind, &share);
    if (status < 0) return status;
    uint32_t identifier = share->identifier;
    holdShare(share);
    status = mapShare(currentProcess->addressSpace, share, &address);
    if (status == 0) status = copyToUser(identifierAddress, &identifier, 4);
    releaseShare(share);
    return status < 0 ? status : (int)address;
}

static int mapExistingShare(uint32_t identifier) {
    uint32_t address;
    Share *share = findShare(identifier);
    if (!share) return -X51ErrorNotFound;
    int status = mapShare(currentProcess->addressSpace, share, &address);
    return status < 0 ? status : (int)address;
}

static int executeCall(uint32_t pathAddress, uint32_t arguments, uint32_t environment) {
    char *path = kernelAllocate(X51_LONGEST_PATH);
    if (!path) return -X51ErrorOutOfMemory;
    int status = copyTextFromUser(path, pathAddress, X51_LONGEST_PATH);
    if (status >= 0) status = executeProgram(path, arguments, environment);
    kernelRelease(path, X51_LONGEST_PATH);
    return status;
}

static int growHeapCall(int32_t difference) {
    uint32_t oldEnd;
    int status = growHeap(currentProcess->addressSpace, difference, &oldEnd);
    return status < 0 ? status : (int)oldEnd;
}

static int switchPowerCall(uint32_t action) {
    if (action != X51PowerOff && action != X51PowerRestart) return -X51ErrorInvalid;
    synchronizeVolume();
    switchPower(action);
}

void handleSystemCall(TrapFrame *frame) {
    uint32_t a = frame->gpr[3], b = frame->gpr[4], c = frame->gpr[5], d = frame->gpr[6];
    int result;
    switch (frame->gpr[0]) {
    case X51CallExit: exitProcess((int32_t)((a & 0xFF) << 8));
    case X51CallFork: result = forkProcess(); break;
    case X51CallExecute:
        result = executeCall(a, b, c);
        if (result == 0) return;    // the frame is the new program's
        break;
    case X51CallWait: result = waitForChild((int32_t)a, b, c); break;
    case X51CallProcessIdentity: result = processIdentity(a); break;
    case X51CallSendSignal: result = sendSignal((int32_t)a, b); break;
    case X51CallSetSignalAction: result = setSignalAction(a, b, c); break;
    case X51CallReturnFromSignal: returnFromSignal(frame); return;
    case X51CallSetIdentity: result = setIdentity(a, b); break;
    case X51CallSetProcessGroup: result = setProcessGroup((int32_t)a, (int32_t)b); break;
    case X51CallListProcesses: result = listProcesses(a, b); break;
    case X51CallOpen: result = openFile(a, b, c); break;
    case X51CallClose: result = closeDescriptor((int32_t)a); break;
    case X51CallRead: result = readDescriptor((int32_t)a, b, c); break;
    case X51CallWrite: result = writeDescriptor((int32_t)a, b, c); break;
    case X51CallSeek: result = seekDescriptor((int32_t)a, (int32_t)b, c); break;
    case X51CallDuplicate: result = duplicateDescriptor((int32_t)a, (int32_t)b); break;
    case X51CallPipe: result = openPipe(a); break;
    case X51CallFileInformation: result = fileInformation(a, b, c); break;
    case X51CallDescriptorInformation: result = descriptorInformation((int32_t)a, b); break;
    case X51CallReadDirectory: result = readDirectory((int32_t)a, b, c); break;
    case X51CallMakeDirectory: result = makeDirectory(a, b); break;
    case X51CallRemove: result = removeName(a, b); break;
    case X51CallRename: result = renameFile(a, b); break;
    case X51CallLink: result = linkFile(a, b); break;
    case X51CallMakeSymbolicLink: result = makeSymbolicLink(a, b); break;
    case X51CallReadSymbolicLink: result = readSymbolicLink(a, b, c); break;
    case X51CallSetWorkingDirectory: result = setWorkingDirectory(a); break;
    case X51CallWorkingDirectory: result = workingDirectory(a, b); break;
    case X51CallResizeFile: result = resizeFile((int32_t)a, b); break;
    case X51CallSetPermissions: result = setFilePermissions(a, b); break;
    case X51CallSetOwner: result = setFileOwner(a, b, c); break;
    case X51CallSetModifiedTime: result = setFileModifiedTime(a, b); break;
    case X51CallGetAttribute: result = getFileAttribute(a, b, c, d); break;
    case X51CallSetAttribute: result = setFileAttribute(a, b, c, d); break;
    case X51CallRemoveAttribute: result = removeFileAttribute(a, b); break;
    case X51CallListAttributes: result = listFileAttributes(a, b, c); break;
    case X51CallChangeLayer: result = changeLayer(a, b); break;
    case X51CallLayerAt: result = layerAt(a, b); break;
    case X51CallVolumeInformation: result = volumeInformation(a); break;
    case X51CallSynchronize: result = synchronize(); break;
    case X51CallVerifyVolume: result = verifyVolume(a); break;
    case X51CallGrowHeap: result = growHeapCall((int32_t)a); break;
    case X51CallCreateShare: result = createMappedShare(a, b, c); break;
    case X51CallMapShare: result = mapExistingShare(a); break;
    case X51CallUnmapShare: result = unmapShare(currentProcess->addressSpace, a); break;
    case X51CallClock: result = readClock(a); break;
    case X51CallSleep: result = sleepFor(a); break;
    case X51CallPoll: result = pollDescriptors(a, b, (int32_t)c); break;
    case X51CallTerminalControl: result = terminalControl((int32_t)a, b, c); break;
    case X51CallOpenTerminalPair: result = openTerminalPair(a); break;
    case X51CallPublishPort: result = publishPort(a); break;
    case X51CallConnectPort: result = connectPort(a); break;
    case X51CallAcceptPort: result = acceptPort((int32_t)a, b); break;
    case X51CallDraw: result = drawCommands(a, b); break;
    case X51CallDisplayControl: result = controlDisplay(a, b); break;
    case X51CallPower: result = switchPowerCall(a); break;
    case X51CallSystemInformation: result = systemInformation(a); break;
    default: result = -X51ErrorNotSupported;
    }
    frame->gpr[3] = (uint32_t)result;
}

static void faultInProgram(TrapFrame *frame, uint32_t number, const char *what) {
    if (currentProcess->signalHandlers[number] == X51_SIGNAL_DEFAULT) {
        kernelPrint("%s (%d): %s at %x, data address %x, called from %x\n", currentProcess->name, (int)currentProcess->identifier, what,
                    (unsigned)frame->programCounter, (unsigned)frame->dataAddress, (unsigned)frame->lr);
    } else if (currentProcess->pendingSignals & 1u << number) {
        exitProcess((int32_t)number);
    }
    currentProcess->pendingSignals |= 1u << number;
}

void handleTrap(TrapFrame *frame) {
    int fromProgram = (frame->machineState & 0x4000) != 0;
    switch (frame->vector) {
    case 0x300: case 0x400: {
        int isFetch = frame->vector == 0x400;
        uint32_t address = isFetch ? frame->programCounter : frame->dataAddress;
        int isWrite = !isFetch && frame->dataStatus & 0x02000000;
        if (currentProcess->addressSpace && handlePageFault(currentProcess->addressSpace, address, isWrite) == 0) break;
        if (!fromProgram) panic("bad address %x used at %x, called from %x", (unsigned)address, (unsigned)frame->programCounter, (unsigned)frame->lr);
        faultInProgram(frame, X51SignalBadAddress, "bad address used");
        break;
    }
    case 0x500: handleDeviceInterrupt(); break;
    case 0x900: handleTimerInterrupt(); break;
    case 0xC00:
        if (!fromProgram) panic("the kernel called itself");
        handleSystemCall(frame);
        break;
    case 0x800:
        if (!fromProgram) panic("floating point used in the kernel at %x", (unsigned)frame->programCounter);
        loadFloatingPoint(currentProcess->floatingPoint);
        currentProcess->usesFloatingPoint = 1;
        frame->machineState |= 0x2000;
        break;
    default:
        if (!fromProgram) panic("trap %x at %x, called from %x", (unsigned)frame->vector, (unsigned)frame->programCounter, (unsigned)frame->lr);
        if (frame->vector == 0x700 && frame->machineState & 0x20000) faultInProgram(frame, X51SignalTrap, "trap instruction");
        else faultInProgram(frame, X51SignalIllegalInstruction, "illegal instruction");
    }
    if (!fromProgram) return;
    if (rescheduleIsRequested()) yieldProcessor();
    if (currentProcess->pendingSignals) deliverSignals(frame);
}

void kernelMain(void) {
    initializeMemory();
    kernelPrint("X51 1.0\n");
    initializeTranslation();
    initializeProcesses();
    initializeDevices();
    initializeTerminals();
    startFirstProcess("/System/Programs/init");
    runIdleLoop();
}
