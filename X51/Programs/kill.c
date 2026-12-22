// kill: sends a signal, by number, to processes; without one, asks them to end.
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>

int main(int count, char **arguments) {
    int number = SIGTERM, first = 1, status = 0;
    if (count > 1 && arguments[1][0] == '-') { number = atoi(arguments[1] + 1); first = 2; }
    if (first == count) { fprintf(stderr, "usage: kill [-number] process ...\n"); return 2; }
    for (int index = first; index < count; index++) if (kill(atoi(arguments[index]), number) < 0) { perror(arguments[index]); status = 1; }
    return status;
}
