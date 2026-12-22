// seq: numbers in a row: seq last, seq first last, seq first step last.
#include <stdio.h>
#include <stdlib.h>

int main(int count, char **arguments) {
    if (count < 2 || count > 4) { fprintf(stderr, "usage: seq [first [step]] last\n"); return 2; }
    long first = count > 2 ? strtol(arguments[1], NULL, 10) : 1, step = count > 3 ? strtol(arguments[2], NULL, 10) : 1, last = strtol(arguments[count - 1], NULL, 10);
    if (step == 0) return 2;
    for (long number = first; step > 0 ? number <= last : number >= last; number += step) printf("%d\n", (int)number);
    return 0;
}
