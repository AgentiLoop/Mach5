// The smallest program worth having. In a Terminal:
//   cd /Home; cp /System/Examples/hello.c .; cc hello.c; ./hello Ada
#include <stdio.h>

int main(int count, char **arguments) {
    printf("Hello, %s!\n", count > 1 ? arguments[1] : "world");
    return 0;
}
