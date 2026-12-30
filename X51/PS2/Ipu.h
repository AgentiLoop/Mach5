// The Emotion Engine's picture decoder: pieces of MPEG-2 (and MPEG-1) pictures, one command at a time.
#ifndef IPU_H
#define IPU_H

#include <stdint.h>

#define IPU_WORDS 1024                  // quads that a command may have begun to read: more than a macroblock ever needs
#define IPU_OUT 4096
#define IPU_WAITING 10                  // quads that it takes before it has use for them: eight, and two that it reads
typedef struct {
    uint32_t command, control, data, top;
    int isBusy, step;                   // step: how far the command is, over its macroblocks
    uint8_t in[IPU_WORDS * 16]; uint32_t inCount, at, reached;      // at: the bit where the command goes on; reached: how far it has looked
    uint8_t out[IPU_OUT * 16]; uint32_t outFirst, outCount;
    uint8_t weights[2][64];             // for blocks of their own, and for differences; as they lie in a block
    uint16_t colors[16];
    uint32_t limits[2];
    int before[3];                      // the last average of each color
    uint32_t scale;
} Ipu;

void ipuReset(Ipu *ipu);
int ipuWrite(Ipu *ipu, uint32_t address, uint32_t value);       // whether a command is done
uint64_t ipuRead(const Ipu *ipu, uint32_t address);
uint32_t ipuPut(Ipu *ipu, const uint8_t *quads, uint32_t count, int *isDone);       // how many it took
uint32_t ipuTake(Ipu *ipu, uint8_t *quads, uint32_t count, int *isDone);     // how many there were
#endif
