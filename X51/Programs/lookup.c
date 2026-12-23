// lookup: the Internet addresses of a computer.
#include <stdio.h>
#include <string.h>
#include "X51.h"

int main(int count, char **arguments) {
    uint32_t addresses[16];
    char text[X51_ADDRESS_TEXT];
    if (count != 2) { fprintf(stderr, "usage: lookup name\n"); return 2; }
    int found = x51LookUpName(arguments[1], addresses, 16);
    if (found < 0) { fprintf(stderr, "lookup: %s: %s\n", arguments[1], found == -X51ErrorNotFound ? "There is no such name" : strerror(-found)); return 1; }
    for (int index = 0; index < found; index++) puts(x51AddressText(addresses[index], text));
    return 0;
}
