// ps: the processes there are.
#include <stdio.h>
#include "X51.h"

int main(void) {
    static struct X51ProcessInformation processes[256];
    static const char *const states[] = { "?", "ready", "asleep", "ended" };
    int count = x51ListProcesses(processes, 256);
    printf("%6s %6s %5s %-7s %8s %8s %8s %9s  %s\n", "ID", "PARENT", "USER", "STATE", "MEMORY", "SHARES", "VIDEO", "TIME", "NAME");
    for (int index = count - 1; index >= 0; index--) {
        const struct X51ProcessInformation *process = &processes[index];
        printf("%6d %6d %5u %-7s %6uKB %6uKB %6uKB %5u.%02us  %s\n", (int)process->process, (int)process->parent, process->user, states[process->state & 3], process->memoryPages * 4, process->sharePages * 4, process->videoPages * 4,
               process->processorMilliseconds / 1000, process->processorMilliseconds % 1000 / 10, process->name);
    }
    return 0;
}
