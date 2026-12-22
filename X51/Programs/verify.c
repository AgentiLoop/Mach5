// verify: reads the whole volume against its checksums and counts every name.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(void) {
    struct X51VolumeVerification result;
    int status = x51VerifyVolume(&result);
    if (status < 0) { fprintf(stderr, "verify: %s\n", strerror(-status)); return 1; }
    printf("%u files and directories, %u blocks read\n%u damaged blocks, %u wrong name counts, %u bad directory entries\n", result.nodesChecked, result.blocksChecked,
           result.damagedBlocks, result.wrongLinkCounts, result.badDirectoryEntries);
    return result.damagedBlocks + result.wrongLinkCounts + result.badDirectoryEntries != 0;
}
