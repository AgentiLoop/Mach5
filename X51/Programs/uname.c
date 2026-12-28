// uname: the system's name; -a everything about it.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    struct X51SystemInformation system;
    if (x51SystemInformation(&system) < 0) return 1;
    if (count > 1 && strcmp(arguments[1], "-a") == 0) {
        char speed[24] = "";
        if (system.processorMegahertz) snprintf(speed, sizeof speed, " at %u MHz", system.processorMegahertz);
        char video[48] = "";
        if (system.videoBytes) snprintf(video, sizeof video, ", %u of %u MB of video memory free", system.freeVideoBytes >> 20, system.videoBytes >> 20);
        printf("%s %s %s, %s%s, %u of %u MB of memory free%s, %u processes\n", system.systemName, system.hostName, system.release, system.machine,
               speed, (unsigned)(system.freeMemoryBytes >> 20), (unsigned)(system.memoryBytes >> 20), video, system.processCount);
    } else {
        puts(system.systemName);
    }
    return 0;
}
