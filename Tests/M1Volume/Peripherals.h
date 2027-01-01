// In place of the kernel's, so that X51/Kernel/AppleSilicon/Volume.c runs on this Mac (volume.c).
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "Strata.h"
#define PAGE_SIZE 4096u
#define VOLUME_ALIGNMENT 0x4000
#define VOLUME_MARK 0x656D756C6F563135
#define START_IS_STARTER 1
extern uint64_t startFlags;
void startOtherKernel(uint8_t *image, uint32_t byteCount, int isTrial);
extern uint64_t volumeAddress;
extern struct { uint64_t endOfData; } bootArguments;
extern StrataDevice storageDevice;
#define kernelAddress(address) ((void *)(uintptr_t)(address))
#define kernelAllocate(byteCount) calloc(1, byteCount)
#define kernelRelease(memory, byteCount) free(memory)
#define allocateProgramPageRow(count) calloc(count, PAGE_SIZE)
void kernelPrint(const char *format, ...);
uint32_t uptimeMilliseconds(void);
uint32_t wallClockSeconds(void);
void noteTime(uint32_t seconds);
static inline int openDeviceTree(void) { return 1; }
static inline void startDrive(void) {}
static inline void startOtherProcessors(int isAsked) { (void)isAsked; }
static inline void startUsb(void) {}
static inline void startEthernet(void) {}
static inline void startGpu(void) {}
static inline void startSockets(void) {}
static inline void prepareNetwork(void) {}
static inline void startSound(void) {}
static inline void startFirstMonitor(void) {}
int driveIsReady(void);
uint32_t driveBlockCount(void);
int readDrive(uint32_t firstBlock, uint32_t blockCount, void *memory);
void letDriveBeWritten(uint32_t firstBlock, uint32_t blockCount);
int writeDrive(uint32_t firstBlock, uint32_t blockCount, const void *memory);
int flushDrive(void);
