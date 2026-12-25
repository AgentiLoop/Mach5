// Interrupts, faults and system calls as the PowerPC 750 reports them, and the frames
// programs are started and interrupted with.
#include "Kernel.h"

#define MACHINE_STATE_PROGRAM 0x4000u
#define STATUS_WRITE 0x02000000u        // DSISR: the access was a store
#define STATE_TRAP_INSTRUCTION 0x20000u // SRR1, at a program exception

void handleTrap(TrapFrame *frame) {
    int fromProgram = (frame->machineState & MACHINE_STATE_PROGRAM) != 0;
    switch (frame->vector) {
    case 0x300: case 0x400: {
        int isFetch = frame->vector == 0x400;
        uint32_t address = isFetch ? frame->programCounter : frame->dataAddress;
        int isWrite = !isFetch && frame->dataStatus & STATUS_WRITE;
        if (currentProcess->addressSpace && handlePageFault(currentProcess->addressSpace, address, isWrite) == 0) break;
        if (!fromProgram && !isFetch && currentProcess->addressSpace && replaceLostPage(currentProcess->addressSpace, address)) break;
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
        loadFloatingPoint(&currentThread->floatingPoint);
        currentThread->usesFloatingPoint = 1;
        frame->machineState |= MACHINE_STATE_FLOATING_POINT;
        break;
    default:
        if (!fromProgram) panic("trap %x at %x, called from %x", (unsigned)frame->vector, (unsigned)frame->programCounter, (unsigned)frame->lr);
        if (frame->vector == 0x700 && frame->machineState & STATE_TRAP_INSTRUCTION) faultInProgram(frame, X51SignalTrap, "trap instruction");
        else faultInProgram(frame, X51SignalIllegalInstruction, "illegal instruction");
    }
    if (fromProgram) prepareToLeaveKernel(frame);
}

#define SWITCH_FRAME_SIZE 96u   // what switchStacks takes off the stack

uintptr_t prepareFirstSwitch(TrapFrame *frame, void (*body)(void)) {
    uint32_t *switchFrame = (uint32_t *)((uint8_t *)frame - SWITCH_FRAME_SIZE);
    switchFrame[SWITCH_FRAME_SIZE / 4 + 1] = (uint32_t)body;    // the caller's place for the return address
    return (uintptr_t)switchFrame;
}

void prepareProgramFrame(TrapFrame *frame, uintptr_t entry, uintptr_t stackPointer, uint32_t argumentCount, uintptr_t arguments, uintptr_t environment) {
    memset(frame, 0, sizeof *frame);
    frame->programCounter = entry;
    frame->machineState = USER_MACHINE_STATE;
    frame->gpr[1] = stackPointer;
    frame->gpr[3] = argumentCount;
    frame->gpr[4] = arguments;
    frame->gpr[5] = environment;
}

int prepareSignalFrame(TrapFrame *frame, uintptr_t recordAddress, uintptr_t handler, uint32_t number, uintptr_t trampoline) {
    uint32_t backChain[4] = { frame->gpr[1], 0, 0, 0 };
    int status = copyToUser(recordAddress - sizeof backChain, backChain, sizeof backChain);
    if (status < 0) return status;
    frame->gpr[1] = recordAddress - sizeof backChain;
    frame->gpr[3] = number;
    frame->lr = trampoline;
    frame->programCounter = handler;
    return 0;
}

uintptr_t signalRecordAddress(const TrapFrame *frame) { return frame->gpr[1] + 16; }

void restoreProgramFrame(TrapFrame *frame, const TrapFrame *saved, int usesFloatingPoint) {
    *frame = *saved;
    frame->machineState = USER_MACHINE_STATE | (usesFloatingPoint ? saved->machineState & MACHINE_STATE_FLOATING_POINT : 0);
}
