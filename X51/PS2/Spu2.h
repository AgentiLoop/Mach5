// The PlayStation 2's sound chip: two times 24 voices, whose samples are in 2 MB of its own, and two streams beside them.
#ifndef SPU2_H
#define SPU2_H

#include <stdint.h>

#define SPU_MEMORY (1u << 20)           // in halfwords
#define SPU_RATE 48000

typedef struct {
    uint32_t at, start, repeat;         // in halfwords
    uint32_t phase;                     // 4096: one sample
    int16_t samples[28 + 3];            // the last three of the block before, then its own
    int past[2], isOn, isNew, phaseOf, level;   // phaseOf: attack, decay, sustain, release
    uint32_t wait;
} SpuVoice;
typedef struct {
    SpuVoice voices[24];
    uint32_t transfer, ends, streamAt;
    int streamHalf, wantsStream;        // 1: the next 512 halfwords of the stream may come
} SpuCore;
typedef struct {
    uint16_t *memory;
    uint16_t registers[0x400];          // both cores', and what they share
    SpuCore cores[2];
    uint16_t interrupts;                // which core found its place
    int hasInterrupt;
    int16_t heard[4096][2];             // a ring of what is finished
    uint32_t heardFirst, heardCount;
    uint64_t heardAt;                   // of the IOP's cycles
} Spu2;

int spuOpen(Spu2 *spu);
void spuClose(Spu2 *spu);
void spuReset(Spu2 *spu);
uint16_t spuRead(Spu2 *spu, uint32_t address);
void spuWrite(Spu2 *spu, uint32_t address, uint16_t value);
uint32_t spuTransfer(Spu2 *spu, int core, uint16_t *halves, uint32_t count, int isWriting);     // by DMA; how many it took
void spuStep(Spu2 *spu);                // one sample
uint32_t spuTake(Spu2 *spu, int16_t (*samples)[2], uint32_t most);
#endif
