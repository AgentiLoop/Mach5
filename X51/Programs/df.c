// df: how full the volume is.
#include <stdio.h>
#include "X51.h"

int main(void) {
    struct X51VolumeInformation volume;
    if (x51VolumeInformation(&volume) < 0) return 1;
    unsigned usedBlocks = volume.blockCount - volume.freeBlockCount, blocksPerMegabyte = 1048576 / volume.blockSize;
    printf("%s: %u of %u MB used (%u%%), %u MB free, generation %u, %u layers\n", volume.volumeName, usedBlocks / blocksPerMegabyte, volume.blockCount / blocksPerMegabyte,
           (unsigned)(usedBlocks * 100ull / volume.blockCount), volume.freeBlockCount / blocksPerMegabyte, volume.generation, volume.layerCount);
    return 0;
}
