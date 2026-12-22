// sleep: waits so many seconds.
#include <stdio.h>
#include <stdlib.h>
#include "X51.h"

int main(int count, char **arguments) {
    if (count != 2) { fprintf(stderr, "usage: sleep seconds\n"); return 2; }
    return x51Sleep((uint32_t)(atof(arguments[1]) * 1000)) < 0;
}
