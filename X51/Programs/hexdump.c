// hexdump: bytes as numbers and as text.
#include <ctype.h>
#include <stdio.h>

int main(int count, char **arguments) {
    FILE *file = count > 1 ? fopen(arguments[1], "r") : stdin;
    if (!file) { perror(arguments[1]); return 1; }
    unsigned char bytes[16];
    size_t length;
    for (unsigned offset = 0; (length = fread(bytes, 1, sizeof bytes, file)) > 0; offset += 16) {
        printf("%08x ", offset);
        for (size_t index = 0; index < 16; index++) { if (index < length) printf(index == 8 ? "  %02x" : " %02x", bytes[index]); else fputs(index == 8 ? "    " : "   ", stdout); }
        fputs("  ", stdout);
        for (size_t index = 0; index < length; index++) putchar(isprint(bytes[index]) ? bytes[index] : '.');
        putchar('\n');
    }
    return 0;
}
