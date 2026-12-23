// uname: the system's name; -a everything about it.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    struct X51SystemInformation system;
    if (x51SystemInformation(&system) < 0) return 1;
    if (count > 1 && strcmp(arguments[1], "-a") == 0) {
        printf("%s %s %s, %s at %u MHz, %u of %u MB of memory free, %u of %u MB of video memory free, %u processes\n", system.systemName, system.hostName, system.release, system.machine,
               system.processorHertz / 1000000, system.freeMemoryBytes >> 20, system.memoryBytes >> 20, system.freeVideoBytes >> 20, system.videoBytes >> 20, system.processCount);
    } else {
        puts(system.systemName);
    }
    return 0;
}
