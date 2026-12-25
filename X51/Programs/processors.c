// processors: how many run programs. "processors start" starts those that do not run yet.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    if (count > 1) {
        if (count > 2 || strcmp(arguments[1], "start") != 0) { fprintf(stderr, "usage: processors [start]\n"); return 2; }
        x51SwitchPower(X51PowerAllProcessors);
        x51Sleep(200);
    }
    printf("%d\n", x51ProcessorCount());
    return 0;
}
