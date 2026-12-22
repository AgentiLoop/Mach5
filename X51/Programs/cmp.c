// cmp: whether two files are the same, and where they first are not.
#include <stdio.h>

int main(int count, char **arguments) {
    if (count != 3) { fprintf(stderr, "usage: cmp file file\n"); return 2; }
    FILE *left = fopen(arguments[1], "r"), *right = fopen(arguments[2], "r");
    if (!left || !right) { perror(left ? arguments[2] : arguments[1]); return 2; }
    for (unsigned position = 0;; position++) {
        int leftByte = fgetc(left), rightByte = fgetc(right);
        if (leftByte != rightByte) { printf("%s and %s differ at byte %u\n", arguments[1], arguments[2], position); return 1; }
        if (leftByte == EOF) return 0;
    }
}
