// attr: a file's attributes. attr file lists them; attr file name shows one;
// attr file name value sets it; attr -d file name takes it away.
#include <ctype.h>
#include <stdio.h>
#include <string.h>
#include "X51.h"

static int report(const char *path, int result) {
    if (result >= 0) return 0;
    fprintf(stderr, "attr: %s: %s\n", path, strerror(-result));
    return 1;
}

static void showValue(const char *value, int length) {
    int isText = 1;
    for (int index = 0; index < length; index++) if (!isprint(value[index]) && value[index] != '\n') isText = 0;
    if (isText) printf("%.*s\n", length, value);
    else { for (int index = 0; index < length; index++) printf("%02x", (unsigned char)value[index]); putchar('\n'); }
}

int main(int count, char **arguments) {
    char names[4096], value[4096];
    if (count == 4 && strcmp(arguments[1], "-d") == 0) return report(arguments[2], x51RemoveAttribute(arguments[2], arguments[3]));
    if (count == 4) return report(arguments[1], x51SetAttribute(arguments[1], arguments[2], arguments[3], strlen(arguments[3])));
    if (count == 3) {
        int length = x51GetAttribute(arguments[1], arguments[2], value, sizeof value);
        if (length >= 0) showValue(value, length);
        return report(arguments[1], length);
    }
    if (count != 2) { fprintf(stderr, "usage: attr file [name [value]], attr -d file name\n"); return 2; }
    int total = x51ListAttributes(arguments[1], names, sizeof names);
    for (int position = 0; position < total; position += (int)strlen(names + position) + 1) {
        int length = x51GetAttribute(arguments[1], names + position, value, sizeof value);
        printf("%s: ", names + position);
        if (length >= 0) showValue(value, length);
    }
    return report(arguments[1], total);
}
