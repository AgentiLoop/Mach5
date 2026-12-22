// shutdown: saves the volume and switches the machine off; -r starts it again.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    int result = x51SwitchPower(count > 1 && strcmp(arguments[1], "-r") == 0 ? X51PowerRestart : X51PowerOff);
    fprintf(stderr, "shutdown: %s\n", strerror(-result));
    return 1;
}
